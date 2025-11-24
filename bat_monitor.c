#include "bat_monitor.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "qmsd_utils.h"
#include "string.h"

#define TAG "BATTERY"

#define ADC_READ_LENGTH 20
#define BAT_ADC_ATTEN ADC_ATTEN_DB_12
#define BAT_ADC_BITWIDTH ADC_BITWIDTH_12
#define BAT_ADC_UNIT ADC_UNIT_1
#define DEFAULT_FILTER_ALPHA 0.3f                // 默认低通滤波系数 (0 < alpha < 1)
#define DEFAULT_CHARGING_VOLTAGE_THRESHOLD 4400  // 默认充电电压阈值 (mV)

static adc_oneshot_unit_handle_t g_adc_handle = NULL;
static adc_cali_handle_t g_adc_cali_handle = NULL;
static adc_channel_t g_bat_adc_channel = ADC_CHANNEL_0;
static uint32_t g_bat_voltage = 0;
static bool g_bat_charge_full = false;
static uint8_t g_bat_percent = 0;
static bool g_usb_valid = false;    // 指示是否有USB插入进行供电
static bool g_is_charging = false;  // 指示是否正在充电（未充满）
static int g_charge_full_pin = -1;
static float g_last_capacity = 0.0f;                                                // 上次计算的电量百分比
static bool g_is_first_read = true;                                                 // 是否首次读取
static float g_voltage_divider_ratio = 2.0f;                                        // 分压系数
static float g_filter_alpha = DEFAULT_FILTER_ALPHA;                                 // 低通滤波系数
static uint32_t g_charging_voltage_threshold = DEFAULT_CHARGING_VOLTAGE_THRESHOLD;  // 充电电压阈值
static bat_monitor_charging_detect_cb_t g_charging_detect_cb = NULL;                // 充电检测回调
static void* g_charging_detect_user_data = NULL;                                    // 充电检测用户数据

/**
 * @brief Initialize the ADC oneshot unit and calibration.
 *
 * @param unit ADC unit.
 * @param channel ADC channel.
 * @param atten ADC attenuation.
 * @return true if initialization is successful, false otherwise.
 */
static bool adc_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten) {
    esp_err_t ret;

    // Initialize ADC oneshot unit
    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = unit,
    };
    ret = adc_oneshot_new_unit(&init_cfg, &g_adc_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create ADC unit: %s", esp_err_to_name(ret));
        return false;
    }

    // Configure ADC channel
    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = atten,
        .bitwidth = BAT_ADC_BITWIDTH,
    };
    ret = adc_oneshot_config_channel(g_adc_handle, channel, &chan_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure ADC channel: %s", esp_err_to_name(ret));
        return false;
    }

    // Initialize ADC calibration
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = unit,
        .chan = channel,
        .atten = atten,
        .bitwidth = BAT_ADC_BITWIDTH,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cali_config, &g_adc_cali_handle);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "ADC calibration: curve fitting");
    } else {
        ESP_LOGW(TAG, "Failed to create curve fitting calibration: %s", esp_err_to_name(ret));
    }
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_config = {
        .unit_id = unit,
        .atten = atten,
        .bitwidth = BAT_ADC_BITWIDTH,
    };
    ret = adc_cali_create_scheme_line_fitting(&cali_config, &g_adc_cali_handle);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "ADC calibration: line fitting");
    } else {
        ESP_LOGW(TAG, "Failed to create line fitting calibration: %s", esp_err_to_name(ret));
    }
#endif

    return true;
}

/**
 * @brief Calculate the battery percentage based on the voltage.
 *
 * @param volt_mv Battery voltage in millivolts.
 * @return uint8_t Battery percentage (0-100).
 */
static uint8_t bat_volt_calculate_percent(uint32_t volt_mv) {
    double y;
    double x = (double)volt_mv / 1000.0;
    if (x < 3.45) {
        y = 0;
    } else if (x >= 3.4 && x <= 3.59) {
        y = 0.0882 * x * x - 0.4418 * x + 0.5476;
    } else if (x > 3.59 && x <= 4.049) {
        y = -5.5508 * x * x * x + 64.741 * x * x - 249.57 * x + 318.5;
    } else if (x > 4.049 && x <= 4.2) {
        y = -2.8846 * x * x + 24.51 * x - 51.049;
    } else {
        y = 1;
    }

    if (y < 0) {
        y = 0;
    };
    // 将y值映射到0到100的范围
    uint8_t y_mapped = y * 100;
    if (y_mapped > 100) {
        y_mapped = 100;
    }
    return y_mapped;
}

/**
 * @brief Read the battery voltage once with improved filtering.
 * Uses standard deviation to filter out outliers.
 *
 * @return uint32_t Battery voltage in millivolts.
 */
static uint32_t bat_adc_volt_read_single() {
    if (!g_adc_handle || !g_adc_cali_handle) {
        ESP_LOGE(TAG, "ADC not initialized");
        return 0;
    }

    int vol[ADC_READ_LENGTH] = { 0 };
    int avg = 0;

    // 读取多次
    for (int i = 0; i < ADC_READ_LENGTH; i++) {
        int adc_raw = 0;
        esp_err_t ret = adc_oneshot_read(g_adc_handle, g_bat_adc_channel, &adc_raw);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read ADC: %s", esp_err_to_name(ret));
            return 0;
        }

        ret = adc_cali_raw_to_voltage(g_adc_cali_handle, adc_raw, &vol[i]);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to convert ADC raw to voltage: %s", esp_err_to_name(ret));
            return 0;
        }

        avg += vol[i];
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    avg /= ADC_READ_LENGTH;

    // 计算标准差
    int std_vol = 0;
    for (int i = 0; i < ADC_READ_LENGTH; i++) {
        std_vol += (vol[i] - avg) * (vol[i] - avg);
    }
    std_vol = (int)sqrt(std_vol / ADC_READ_LENGTH);

    // 过滤掉偏离平均值超过标准差的数据
    int filtered_vol = 0;
    int filtered_count = 0;
    for (int i = 0; i < ADC_READ_LENGTH; i++) {
        if (abs(vol[i] - avg) < std_vol) {
            filtered_vol += vol[i];
            filtered_count++;
        }
    }

    int filtered_result = (filtered_count > 0) ? (filtered_vol / filtered_count) : avg;
    ESP_LOGD(TAG, "filtered_result: %d", filtered_result);

    // 转换为电池电压（考虑分压电阻）
    uint32_t voltage = (uint32_t)(g_voltage_divider_ratio * filtered_result);

    return voltage;
}

/**
 * @brief Compare two uint32_t values.
 *
 * @param a Pointer to the first value.
 * @param b Pointer to the second value.
 * @return int Comparison result.
 */
static int compare_uint32(const void* a, const void* b) {
    // 强制转换为 uint32_t 指针后比较
    uint32_t val_a = *(uint32_t*)a;
    uint32_t val_b = *(uint32_t*)b;

    if (val_a < val_b) {
        return -1;
    } else if (val_a > val_b) {
        return 1;
    } else {
        return 0;
    }
}

/**
 * @brief Calculate the average voltage from a list of voltages.
 *
 * @param volt_list List of voltages.
 * @param num Number of voltages.
 * @return uint32_t Average voltage.
 */
static uint32_t bat_take_average(uint32_t* volt_list, uint32_t num) {
    uint32_t volt_new[num];
    memcpy(volt_new, volt_list, num * sizeof(uint32_t));
    qsort(volt_new, num, sizeof(uint32_t), compare_uint32);
    uint32_t volt_total = 0;
    for (uint32_t i = 3; i < num - 3; i++) {
        volt_total += volt_new[i];
    }
    return volt_total / (num - 6);
}

/**
 * @brief Detect charging state using callback or voltage threshold.
 *
 * @param voltage Current battery voltage in millivolts.
 * @param is_charging Output parameter for charging state.
 * @param is_charge_full Output parameter for charge full state.
 */
static void detect_charging_state(uint32_t voltage, bool* is_charging, bool* is_charge_full) {
    // Try to use callback first
    if (g_charging_detect_cb) {
        if (g_charging_detect_cb(g_charging_detect_user_data, is_charging, is_charge_full)) {
            return;
        }
    }

    // Fallback to voltage-based detection
    bool usb_detected = voltage > g_charging_voltage_threshold;

    if (usb_detected) {
        // Check charge full pin if configured
        if (g_charge_full_pin >= 0 && gpio_get_level(g_charge_full_pin) == 1) {
            *is_charging = false;
            *is_charge_full = true;
        } else {
            *is_charging = true;
            *is_charge_full = false;
        }
    } else {
        *is_charging = false;
        *is_charge_full = false;
    }
}

/**
 * @brief Task to update the battery status periodically.
 *
 * @param param Task parameter (unused).
 */
static void bat_update_task(void* param) {
    uint8_t bat_average_num = 12;
    uint32_t bat_average[bat_average_num];
    uint8_t bat_ave_pos = 0;
    uint32_t volt_min = 0xffffff;

    // 避免开机的时候因为1阶滤波的迟滞, 读取10次电压进平均值
    for (uint8_t i = 0; i < bat_average_num; i++) {
        uint32_t voltage = bat_adc_volt_read_single();
        bat_average[i] = voltage;
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    while (1) {
        uint32_t voltage = bat_adc_volt_read_single();

        // 检测充电状态
        bool is_charging = false;
        bool is_charge_full = false;
        detect_charging_state(voltage, &is_charging, &is_charge_full);

        // 记录状态变化事件
        bool was_charging = g_is_charging;
        bool usb_was_valid = g_usb_valid;
        g_usb_valid = (is_charging || is_charge_full);
        bool usb_unplugged = usb_was_valid && !g_usb_valid;
        bool charging_started = !was_charging && is_charging;

        // 更新充电状态
        g_is_charging = is_charging;
        g_bat_charge_full = is_charge_full;

        // 充电完成时，设置电量为 100%
        if (is_charge_full) {
            g_bat_voltage = g_charging_voltage_threshold;
            g_bat_percent = 100;
            g_last_capacity = 100.0f;
            g_is_first_read = false;
            ESP_LOGD(TAG, "Battery fully charged");
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // USB拔出时或充电开始时，重新计算电量
        if (usb_unplugged || charging_started) {
            if (usb_unplugged) {
                ESP_LOGI(TAG, "USB unplugged, recalculating battery capacity");
            } else {
                ESP_LOGI(TAG, "Charging started, resetting voltage lock");
            }
            vTaskDelay(pdMS_TO_TICKS(200));
            for (uint8_t i = 0; i < bat_average_num; i++) {
                uint32_t vol = bat_adc_volt_read_single();
                bat_average[i] = vol;
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            bat_ave_pos = 0;
            volt_min = 0xffffff;
            // USB拔出时重置首次读取标志
            if (usb_unplugged) {
                g_is_first_read = true;
            }
        }

        // 更新电压环形缓冲区
        bat_average[bat_ave_pos] = voltage;
        bat_ave_pos = (bat_ave_pos == (bat_average_num - 1)) ? 0 : bat_ave_pos + 1;
        uint32_t bat_ave = bat_take_average(bat_average, bat_average_num);

        // 在放电状态下锁存最低值，充电状态下使用当前值
        if (is_charging) {
            g_bat_voltage = bat_ave;
        } else {
            if (volt_min > bat_ave) {
                volt_min = bat_ave;
            }
            g_bat_voltage = volt_min;
        }

        // 计算当前电量百分比
        float current_capacity = (float)bat_volt_calculate_percent(g_bat_voltage);

        // 应用低通滤波和单调性约束
        if (!g_is_first_read) {
            // 应用低通滤波器
            float filtered_capacity = g_filter_alpha * current_capacity + (1.0f - g_filter_alpha) * g_last_capacity;

            if (is_charging) {
                // 充电状态，电量不应该减少
                if (filtered_capacity < g_last_capacity) {
                    ESP_LOGD(TAG, "Capacity decreased in charging state (%.1f%% -> %.1f%%), keeping previous value", g_last_capacity, filtered_capacity);
                    filtered_capacity = g_last_capacity;
                }
            } else {
                // 放电状态，电量不应该增加
                if (filtered_capacity > g_last_capacity) {
                    ESP_LOGD(TAG, "Capacity increased in discharging state (%.1f%% -> %.1f%%), keeping previous value", g_last_capacity, filtered_capacity);
                    filtered_capacity = g_last_capacity;
                }
            }
            current_capacity = filtered_capacity;
        } else {
            // 首次读取，直接使用当前值
            g_is_first_read = false;
        }

        // 更新全局变量
        g_last_capacity = current_capacity;
        g_bat_percent = (uint8_t)current_capacity;

        ESP_LOGD(TAG, "Voltage: %" PRIu32 " mV, Percent: %d%%, Charging: %d, Full: %d", g_bat_voltage, g_bat_percent, is_charging, is_charge_full);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/**
 * @brief Initialize the battery monitoring system with configuration.
 *
 * @param config Battery monitor configuration.
 * @return true if initialization is successful, false otherwise.
 */
bool bat_monitor_init(const bat_monitor_config_t* config) {
    if (!config) {
        ESP_LOGE(TAG, "Invalid configuration");
        return false;
    }

    // 验证分压系数
    if (config->voltage_divider_ratio <= 0.0f) {
        ESP_LOGE(TAG, "Invalid voltage divider ratio: %.2f", config->voltage_divider_ratio);
        return false;
    }

    // 保存配置
    g_voltage_divider_ratio = config->voltage_divider_ratio;
    g_filter_alpha = (config->filter_alpha > 0.0f && config->filter_alpha < 1.0f) ? config->filter_alpha : DEFAULT_FILTER_ALPHA;
    g_charging_voltage_threshold = (config->charging_voltage_threshold > 0) ? config->charging_voltage_threshold : DEFAULT_CHARGING_VOLTAGE_THRESHOLD;
    g_charging_detect_cb = config->charging_detect_cb;
    g_charging_detect_user_data = config->charging_detect_user_data;
    g_charge_full_pin = config->charge_full_pin;

    // 配置充电完成检测引脚
    if (config->charge_full_pin >= 0) {
        gpio_config_t io_conf = {
            .pin_bit_mask = 1ULL << config->charge_full_pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t ret = gpio_config(&io_conf);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to configure charge full pin: %s", esp_err_to_name(ret));
            return false;
        }
    }

    g_bat_adc_channel = config->adc_channel;

    // 初始化ADC
    if (!adc_init(BAT_ADC_UNIT, g_bat_adc_channel, BAT_ADC_ATTEN)) {
        ESP_LOGE(TAG, "Failed to initialize ADC");
        return false;
    }

    ESP_LOGI(TAG, "Battery monitor initialized: ADC channel=%d, divider=%.2f, alpha=%.2f, threshold=%" PRIu32 "mV", config->adc_channel,
             g_voltage_divider_ratio, g_filter_alpha, g_charging_voltage_threshold);

    // 创建电池监控任务
    qmsd_thread_create(bat_update_task, "bat_mon", 4 * 1024, NULL, 6, NULL, 1, 1);

    return true;
}

/**
 * @brief Deinitialize the battery monitoring system and free resources.
 */
void bat_monitor_deinit(void) {
    if (g_adc_handle) {
        adc_oneshot_del_unit(g_adc_handle);
        g_adc_handle = NULL;
    }

    if (g_adc_cali_handle) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_delete_scheme_curve_fitting(g_adc_cali_handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
        adc_cali_delete_scheme_line_fitting(g_adc_cali_handle);
#endif
        g_adc_cali_handle = NULL;
    }

    ESP_LOGI(TAG, "Battery monitor deinitialized");
}

/**
 * @brief Get the current battery percentage.
 *
 * @return uint8_t Battery percentage (0-100).
 */
uint8_t bat_monitor_get_percent(void) {
    return g_bat_percent;
}

/**
 * @brief Check if USB power is valid.
 *
 * @return bool true if USB power is valid, false otherwise.
 */
bool bat_monitor_get_usb_valid(void) {
    return g_usb_valid;
}

/**
 * @brief Get the current battery voltage in millivolts.
 *
 * @return uint32_t Battery voltage in millivolts.
 */
uint32_t bat_monitor_get_volt_mv(void) {
    return g_bat_voltage;
}

/**
 * @brief Check if the battery is currently charging.
 *
 * @return bool true if the battery is charging, false otherwise.
 */
bool bat_monitor_is_charging(void) {
    return g_is_charging;
}

/**
 * @brief Check if the battery is fully charged.
 *
 * @return bool true if the battery is fully charged, false otherwise.
 */
bool bat_monitor_is_charge_full(void) {
    return g_bat_charge_full;
}

// 电池低电量播报相关变量
static bool low_battery_notified = false;   // 是否已经播报过低电量
static uint8_t low_battery_threshold = 20;  // 低电量阈值（20%）

/**
 * @brief Check and trigger low battery notification.
 */
void bat_monitor_check_low_battery_notification(void) {
    uint8_t current_battery = bat_monitor_get_percent();
    bool is_charging = bat_monitor_is_charging();

    // 如果正在充电，重置低电量播报标志
    if (is_charging) {
        if (low_battery_notified) {
            ESP_LOGI(TAG, "Device is charging, reset low battery notification flag");
            low_battery_notified = false;
        }
        return;
    }

    // 检查是否达到低电量阈值且未播报过
    if (current_battery <= low_battery_threshold && !low_battery_notified && current_battery != 0) {
        ESP_LOGI(TAG, "Low battery detected: %d%%, playing low battery notification", current_battery);
        // chat_notify_audio_play(NOTIFY_LOW_BATTERY, NULL);
        low_battery_notified = true;
    }

    // 如果电量恢复到阈值以上，重置播报标志（可选，防止电量波动时重复播报）
    if (current_battery > low_battery_threshold + 5) {  // 电量恢复到25%以上时重置
        if (low_battery_notified) {
            ESP_LOGI(TAG, "Battery recovered to %d%%, reset low battery notification flag", current_battery);
            low_battery_notified = false;
        }
    }
}

/**
 * @brief Check if battery status has changed.
 *
 * @return bool true if battery status changed, false otherwise.
 */
bool bat_monitor_check_status_change(void) {
    static uint8_t last_bat_percent = 0;
    static bool last_bat_charging = false;
    static bool first_check = true;

    uint8_t current_battery = bat_monitor_get_percent();
    bool current_charging = bat_monitor_is_charging();

    // 第一次检查时，只记录当前值，不触发上报
    if (first_check) {
        last_bat_percent = current_battery;
        last_bat_charging = current_charging;
        first_check = false;
        return false;
    }

    // 检查是否有变化
    if (current_battery != last_bat_percent || current_charging != last_bat_charging) {
        ESP_LOGI(TAG, "Battery status changed: %d%% -> %d%%, charging: %d -> %d", last_bat_percent, current_battery, last_bat_charging, current_charging);
        last_bat_percent = current_battery;
        last_bat_charging = current_charging;
        return true;
    }

    return false;
}
