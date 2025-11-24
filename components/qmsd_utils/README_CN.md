# QMSD Utils

一个为 ESP32/ESP-IDF 项目提供的综合实用工具库, 提供嵌入式开发常用的工具和辅助函数.

## 功能特性

- **时间管理**: 获取/设置系统时间, 支持时区配置
- **设备信息**: 获取 MAC 地址和设备 ID
- **调试工具**: 任务监控和堆内存分析
- **CRC16 校验**: 快速 CRC16/MODBUS 校验和实现
- **内存管理**: 支持 PSRAM 的内存分配, 带自动降级
- **线程管理**: FreeRTOS 任务创建, 支持 PSRAM 栈
- **错误处理**: 全面的错误检查宏
- **ESP-IDF 兼容**: 支持 ESP-IDF v4.x 到 v5.5+

## API 参考

### 时间函数

```c
// 获取当前时间(毫秒), 时间未设置时返回 0
uint64_t qmsd_get_time_ms();

// 获取当前时间(秒), 时间未设置时返回 0
uint32_t qmsd_get_time_sec();

// 设置时区为 CST-8 (中国标准时间)
void qmsd_time_set_timezone_cst_8();

// 获取当前时间的 struct tm 结构
struct tm* qmsd_time_get_tm();

// 从时间戳设置系统时间
void qmsd_time_set_time(time_t timestamp);
```

### 设备信息

```c
// 获取设备 MAC 地址字符串 (格式: "aabbccddeeff")
char* qmsd_get_device_mac_id();
```

### 调试工具

```c
// 打印 FreeRTOS 任务状态 (按 interval_time 限流)
void qmsd_debug_task_print(uint32_t interval_time);

// 打印堆内存信息 (按 interval_time 限流)
void qmsd_debug_heap_print(uint32_t caps, uint32_t interval_time);

// 打印堆内存变化 (相对于上次刷新)
void qmsd_debug_heap_diff_print(uint32_t caps, uint8_t refresh);
```

### CRC16 函数

```c
// 计算单个缓冲区的 CRC16/MODBUS 校验和
uint16_t crc16tablefast(uint8_t *data, uint32_t len);

// 计算两个缓冲区的 CRC16/MODBUS 校验和
uint16_t crc16tablefast_muti(uint8_t *data, uint32_t len, 
                             uint8_t *data1, uint32_t len1);
```

### 内存管理

```c
// 分配内存 (优先 PSRAM, 降级到内部 RAM)
void* qmsd_malloc(size_t size);

// 释放内存
void qmsd_free(void* p);
```

**宏定义:**
```c
// 在内部 RAM 中分配
#define QMSD_MALLOC(x)

// 在 PSRAM 中分配
#define QMSD_MALLOC_PSRAM(x)

// 释放内存
#define QMSD_FREE(x)
```

### 线程管理

```c
// 创建 FreeRTOS 任务, 支持 PSRAM 栈
esp_err_t qmsd_thread_create(
    TaskFunction_t main_func,
    const char* const name,
    const uint32_t stack,
    void* const arg,
    UBaseType_t prio,
    TaskHandle_t* const p_handle,
    BaseType_t core_id,
    uint8_t stack_in_ext  // 1: 栈分配在 PSRAM
);

// 删除当前任务 (p_handle 必须为 NULL)
void qmsd_thread_delete(TaskHandle_t* p_handle);
```

### 错误处理宏

```c
// 检查条件并返回错误, 带日志
QMSD_ERROR_CHECK(condition, error_code, format, ...)

// 断言错误码为 OK
QMSD_ERROR_ASSERT(error_code)

// 检查条件并跳转到标签, 带日志
QMSD_ERROR_GOTO(condition, label, format, ...)

// 检查条件并继续循环, 带日志
QMSD_ERROR_CONTINUE(condition, format, ...)

// 检查条件并跳出循环, 带日志
QMSD_ERROR_BREAK(condition, format, ...)

// 检查参数有效性
QMSD_PARAM_CHECK(condition)
```

### 实用工具宏

```c
// RGB888 转 RGB565
#define RGB888TO565(r, g, b)

// 声明嵌入的二进制文件
EMBED_FILES_DECLARE(file_name)
```

## 错误码

```c
typedef enum {
    QMSD_ERR_OK = 0x00,             // 成功
    QMSD_ERR_FAIL,                  // 失败
    QMSD_ERR_INVALID_ARG,           // 无效参数
    QMSD_ERR_MALLOC_FAIL,           // 内存分配失败
    QMSD_ERR_TIMEOUT,               // 超时
    // ... 更多错误码
} qmsd_err_t;
```

## 使用示例

```c
#include "qmsd_utils.h"

void app_main(void) {
    // 设置时区
    qmsd_time_set_timezone_cst_8();
    
    // 获取设备 MAC
    char* mac = qmsd_get_device_mac_id();
    ESP_LOGI("APP", "MAC: %s", mac);
    
    // 分配内存
    uint8_t* buffer = qmsd_malloc(1024);
    QMSD_ERROR_CHECK(buffer == NULL, QMSD_ERR_MALLOC_FAIL, "分配失败");
    
    // 计算 CRC
    uint16_t crc = crc16tablefast(buffer, 1024);
    
    // 创建任务, 栈在 PSRAM
    TaskHandle_t handle;
    qmsd_thread_create(my_task, "my_task", 8192, NULL, 5, &handle, 0, 1);
    
    // 调试堆内存
    qmsd_debug_heap_print(MALLOC_CAP_DEFAULT, pdMS_TO_TICKS(5000));
    
    qmsd_free(buffer);
}
```

## 兼容性

- **ESP-IDF**: v4.x, v5.0+, v5.5+
- **ESP32 系列**: ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6 等
- **PSRAM 支持**: 自动检测和降级

## 依赖项

- FreeRTOS
- ESP-IDF HAL
- 标准 C 库 (time.h, sys/time.h)

## 重要说明

1. **时间函数**: `qmsd_get_time_ms()` 和 `qmsd_get_time_sec()` 在系统时间未设置时返回 0 (参考时间: 2020-01-01 00:00:00)
2. **线程删除**: `qmsd_thread_delete()` 仅支持删除当前任务, 参数必须为 NULL
3. **PSRAM 栈**: 需要 ESP-IDF >= 5.2.0 且启用 `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY`
4. **内存分配**: `qmsd_malloc()` 优先在 PSRAM 分配, 失败时自动降级到内部 RAM

## 许可证

参见项目根目录的许可证信息.

