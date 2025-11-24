# QMSD Utils

A comprehensive utility library for ESP32/ESP-IDF projects, providing common tools and helpers for embedded development.

## Features

- **Time Management**: Get/set system time with timezone support
- **Device Information**: Retrieve MAC address and device ID
- **Debug Tools**: Task monitoring and heap memory analysis
- **CRC16 Calculation**: Fast CRC16/MODBUS checksum implementation
- **Memory Management**: PSRAM-aware memory allocation with fallback
- **Thread Management**: FreeRTOS task creation with PSRAM stack support
- **Error Handling**: Comprehensive error checking macros
- **ESP-IDF Compatibility**: Support for ESP-IDF v4.x to v5.5+

## API Reference

### Time Functions

```c
// Get current time in milliseconds (returns 0 if time not set)
uint64_t qmsd_get_time_ms();

// Get current time in seconds (returns 0 if time not set)
uint32_t qmsd_get_time_sec();

// Set timezone to CST-8 (China Standard Time)
void qmsd_time_set_timezone_cst_8();

// Get current time as struct tm
struct tm* qmsd_time_get_tm();

// Set system time from timestamp
void qmsd_time_set_time(time_t timestamp);
```

### Device Information

```c
// Get device MAC address as string (format: "aabbccddeeff")
char* qmsd_get_device_mac_id();
```

### Debug Tools

```c
// Print FreeRTOS task status (throttled by interval_time)
void qmsd_debug_task_print(uint32_t interval_time);

// Print heap memory information (throttled by interval_time)
void qmsd_debug_heap_print(uint32_t caps, uint32_t interval_time);

// Print heap memory difference since last refresh
void qmsd_debug_heap_diff_print(uint32_t caps, uint8_t refresh);
```

### CRC16 Functions

```c
// Calculate CRC16/MODBUS checksum for single buffer
uint16_t crc16tablefast(uint8_t *data, uint32_t len);

// Calculate CRC16/MODBUS checksum for two buffers
uint16_t crc16tablefast_muti(uint8_t *data, uint32_t len, 
                             uint8_t *data1, uint32_t len1);
```

### Memory Management

```c
// Allocate memory (prefer PSRAM, fallback to internal RAM)
void* qmsd_malloc(size_t size);

// Free memory
void qmsd_free(void* p);
```

**Macros:**
```c
// Allocate in internal RAM
#define QMSD_MALLOC(x)

// Allocate in PSRAM
#define QMSD_MALLOC_PSRAM(x)

// Free memory
#define QMSD_FREE(x)
```

### Thread Management

```c
// Create FreeRTOS task with PSRAM stack support
esp_err_t qmsd_thread_create(
    TaskFunction_t main_func,
    const char* const name,
    const uint32_t stack,
    void* const arg,
    UBaseType_t prio,
    TaskHandle_t* const p_handle,
    BaseType_t core_id,
    uint8_t stack_in_ext  // 1: allocate stack in PSRAM
);

// Delete current task (p_handle must be NULL)
void qmsd_thread_delete(TaskHandle_t* p_handle);
```

### Error Handling Macros

```c
// Check condition and return error with log
QMSD_ERROR_CHECK(condition, error_code, format, ...)

// Assert error code is OK
QMSD_ERROR_ASSERT(error_code)

// Check condition and goto label with log
QMSD_ERROR_GOTO(condition, label, format, ...)

// Check condition and continue loop with log
QMSD_ERROR_CONTINUE(condition, format, ...)

// Check condition and break loop with log
QMSD_ERROR_BREAK(condition, format, ...)

// Check parameter validity
QMSD_PARAM_CHECK(condition)
```

### Utility Macros

```c
// Convert RGB888 to RGB565
#define RGB888TO565(r, g, b)

// Declare embedded binary files
EMBED_FILES_DECLARE(file_name)
```

## Error Codes

```c
typedef enum {
    QMSD_ERR_OK = 0x00,
    QMSD_ERR_FAIL,
    QMSD_ERR_INVALID_ARG,
    QMSD_ERR_MALLOC_FAIL,
    QMSD_ERR_TIMEOUT,
    // ... and more
} qmsd_err_t;
```

## Usage Example

```c
#include "qmsd_utils.h"

void app_main(void) {
    // Set timezone
    qmsd_time_set_timezone_cst_8();
    
    // Get device MAC
    char* mac = qmsd_get_device_mac_id();
    ESP_LOGI("APP", "MAC: %s", mac);
    
    // Allocate memory
    uint8_t* buffer = qmsd_malloc(1024);
    QMSD_ERROR_CHECK(buffer == NULL, QMSD_ERR_MALLOC_FAIL, "Failed to allocate");
    
    // Calculate CRC
    uint16_t crc = crc16tablefast(buffer, 1024);
    
    // Create task with PSRAM stack
    TaskHandle_t handle;
    qmsd_thread_create(my_task, "my_task", 8192, NULL, 5, &handle, 0, 1);
    
    // Debug heap
    qmsd_debug_heap_print(MALLOC_CAP_DEFAULT, pdMS_TO_TICKS(5000));
    
    qmsd_free(buffer);
}
```

## Compatibility

- **ESP-IDF**: v4.x, v5.0+, v5.5+
- **ESP32 Series**: ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6, etc.
- **PSRAM Support**: Automatic detection and fallback

## Dependencies

- FreeRTOS
- ESP-IDF HAL
- Standard C library (time.h, sys/time.h)

## License

See project root for license information.

