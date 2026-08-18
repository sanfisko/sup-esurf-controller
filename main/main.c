/*
 * sup-esurf-controller
 * ESP32 HID Host для подключения к пульту BT13
 * Универсальное управление бесщеточным двигателем
 *
 * Обновление: Экспериментальный абсолютно плавный пуск.
 * ШИМ линейно возрастает от 0 без "прыжка" через мертвую зону.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_bt_device.h"
#include "esp_hidh.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "esp_sleep.h"
#include "driver/rtc_io.h"
#include "esp_rom_sys.h"

static const char *TAG = "BT_MOTOR_CONTROL";

// ==============================================================================
// УНИВЕРСАЛЬНЫЕ НАСТРОЙКИ ОБОРУДОВАНИЯ И КОНТРОЛЛЕРА
// ==============================================================================

#define MOTOR_SPEED_PIN     GPIO_NUM_25
#define MOTOR_DIR_PIN       GPIO_NUM_26
#define LED_PIN             GPIO_NUM_2
#define TOUCH_BUTTON_PIN    GPIO_NUM_27
#define TEMP_SENSOR_PIN     GPIO_NUM_4

// Настройки порогов температуры (в градусах Цельсия)
#define TEMP_WARNING        60.0
#define TEMP_CRITICAL       80.0
#define TEMP_HYST_WARN      55.0  
#define TEMP_HYST_CRIT      70.0  

// Настройки ШИМ (PWM)
#define LEDC_FREQUENCY      5000  
#define LEDC_TIMER          LEDC_TIMER_0
#define LEDC_MODE           LEDC_LOW_SPEED_MODE
#define LEDC_CHANNEL        LEDC_CHANNEL_0
#define LEDC_DUTY_RES       LEDC_TIMER_8_BIT

// Целевой уровень первой скорости (85 из 255 = 33% мощности)
#define MIN_START_PWM       85
#define INVERT_PWM_SIGNAL   0
#define DIR_FORWARD_LEVEL   1
#define DIR_BACKWARD_LEVEL  0

// ==============================================================================
// ТАЙМАУТЫ И ПЛАВНЫЙ ПУСК (SOFT START)
// ==============================================================================

#define MOTOR_STOP_TIMEOUT_MS   2000    
#define AUTO_SLEEP_TIMEOUT_MS   180000  
#define DEEP_SLEEP_HOLD_TIME_MS 3000
#define LONG_PRESS_RELEASE_TIMEOUT_MS 200

// Настройки плавности хода
#define FADE_DELAY_MS        15   
#define PWM_STEP_ACCEL       2    
#define PWM_STEP_DECEL       4    
#define PWM_STEP_EMERGENCY   15   

// ==============================================================================

static esp_bd_addr_t bt13_addr = {0x11, 0xD5, 0xEE, 0x54, 0xCD, 0xC3};

// Глобальные переменные управления
static int speed_level = 0;        
static bool motor_enabled = false; 
static bool long_press_active = false; 
static const int max_speed_level = 3;    

// Термозащита и состояния системы
static float current_temperature = -999.0;
static bool thermal_warning_active = false;
static bool thermal_critical_active = false;
static bool is_shutting_down = false; 

// Пульт и Bluetooth
static uint32_t bt_long_press_start_time = 0;
static uint32_t bt_last_long_press_event_time = 0;
static uint16_t bt_long_press_button = 0;
static bool bt_is_long_press_detected = false;
static uint32_t touch_press_start_time = 0;
static bool intentional_disconnect_flag = false; 
static bool bt13_connected = false;
static bool restart_scan_needed = false;
static bool scanning_in_progress = false;
static uint32_t disconnection_start_time = 0; 

// HID Коды
#define HID_USAGE_SHORT_PLUS    0x0004   
#define HID_USAGE_SHORT_MINUS   0x0008   
#define HID_USAGE_STOP          0x0010   
#define HID_USAGE_LONG_PLUS     0x0001   
#define HID_USAGE_LONG_MINUS    0x0002   

// Функции
static void motor_init(void);
static void print_motor_status(void);
static void short_press_plus(void);
static void short_press_minus(void);
static void start_long_press_plus(void);
static void start_long_press_minus(void);
static void end_long_press(void);
static void motor_stop_command(void);
static void motor_stop(void);
static void led_blink(int times, int delay_ms);
static void enter_deep_sleep(void);

// Задачи
static void bt_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
static void hid_host_cb(void *handler_args, const char *event_name, int32_t event_id, void *param);
static void start_scan_for_bt13(void);
static void connection_monitor_task(void *pvParameters);
static void motor_fade_task(void *pvParameters);
static void temperature_monitor_task(void *pvParameters);

// ---------------------------------------------------------
// ПРОТОКОЛ 1-WIRE ДЛЯ DS18B20 
// ---------------------------------------------------------
static void ds_delay_us(uint32_t us) { esp_rom_delay_us(us); }

static bool ds_reset() {
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(TEMP_SENSOR_PIN, 0); ds_delay_us(480);
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_INPUT); ds_delay_us(70);
    int b = gpio_get_level(TEMP_SENSOR_PIN); ds_delay_us(410);
    return b == 0;
}

static void ds_write_bit(int b) {
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(TEMP_SENSOR_PIN, 0); ds_delay_us(b ? 5 : 60);
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_INPUT); ds_delay_us(b ? 60 : 5);
}

static int ds_read_bit() {
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(TEMP_SENSOR_PIN, 0); ds_delay_us(2);
    gpio_set_direction(TEMP_SENSOR_PIN, GPIO_MODE_INPUT); ds_delay_us(10);
    int b = gpio_get_level(TEMP_SENSOR_PIN); ds_delay_us(50);
    return b;
}

static void ds_write_byte(uint8_t byte) {
    for(int i = 0; i < 8; i++) { ds_write_bit(byte & 1); byte >>= 1; }
}

static uint8_t ds_read_byte() {
    uint8_t byte = 0;
    for(int i = 0; i < 8; i++) { byte |= (ds_read_bit() << i); }
    return byte;
}

static void temperature_monitor_task(void *pvParameters) {
    gpio_config_t ds_conf = {
        .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << TEMP_SENSOR_PIN), .pull_down_en = 0, .pull_up_en = 1, 
    };
    gpio_config(&ds_conf);

    while (1) {
        if (is_shutting_down) {
            vTaskDelay(pdMS_TO_TICKS(1000)); continue;
        }
        bool sensor_valid = false; float read_temp = 0.0;
        if (ds_reset()) {
            ds_write_byte(0xCC); ds_write_byte(0x44); vTaskDelay(pdMS_TO_TICKS(800)); 
            if (ds_reset()) {
                ds_write_byte(0xCC); ds_write_byte(0xBE); 
                uint8_t lsb = ds_read_byte(); uint8_t msb = ds_read_byte();
                int16_t raw_temp = (msb << 8) | lsb; read_temp = (float)raw_temp / 16.0;
                if (read_temp >= -10.0 && read_temp <= 150.0) sensor_valid = true;
            }
        }
        if (sensor_valid) {
            current_temperature = read_temp;
            if (current_temperature >= TEMP_CRITICAL) {
                if (!thermal_critical_active) {
                    ESP_LOGE(TAG, "CRITICAL TEMPERATURE: %.1f C! Stopping motor.", current_temperature);
                    thermal_critical_active = true; thermal_warning_active = true;
                }
            } else if (current_temperature <= TEMP_HYST_CRIT && thermal_critical_active) {
                ESP_LOGI(TAG, "Critical temp cleared: %.1f C.", current_temperature);
                thermal_critical_active = false;
            }
            if (current_temperature >= TEMP_WARNING && !thermal_critical_active) {
                if (!thermal_warning_active) {
                    ESP_LOGW(TAG, "HIGH TEMPERATURE: %.1f C! Limiting power to Level 1.", current_temperature);
                    thermal_warning_active = true;
                }
            } else if (current_temperature <= TEMP_HYST_WARN && thermal_warning_active && !thermal_critical_active) {
                ESP_LOGI(TAG, "Warning temp cleared: %.1f C.", current_temperature);
                thermal_warning_active = false;
            }
        } else {
            if (current_temperature != -999.0) {
                ESP_LOGW(TAG, "Temperature sensor missing or abnormal! Protection bypassed.");
                current_temperature = -999.0;
            }
            if (thermal_critical_active || thermal_warning_active) {
                thermal_critical_active = false; thermal_warning_active = false;
                ESP_LOGI(TAG, "Thermal limits removed.");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// ---------------------------------------------------------
// ЗАДАЧА ПЛАВНОГО ПУСКА (SOFT START)
// ---------------------------------------------------------
static void motor_fade_task(void *pvParameters) {
    int current_pwm_signed = 0;
    
    while (1) {
        if (is_shutting_down) {
            vTaskDelay(pdMS_TO_TICKS(100)); continue;
        }

        int target_pwm_signed = 0;
        if (motor_enabled && speed_level != 0) {
            // Целевой ШИМ по-прежнему высчитывается корректно (85, 170 или 255)
            int abs_target = MIN_START_PWM + ((abs(speed_level) - 1) * (255 - MIN_START_PWM) / (max_speed_level - 1));
            target_pwm_signed = (speed_level > 0) ? abs_target : -abs_target;
        }

        if (current_pwm_signed != target_pwm_signed) {
            
            // Выбираем шаг: торможение, разгон или экстренный стоп
            int step = PWM_STEP_ACCEL;
            if (abs(current_pwm_signed) > abs(target_pwm_signed) || target_pwm_signed == 0) {
                step = PWM_STEP_DECEL;
            }
            if (!bt13_connected) { 
                step = PWM_STEP_EMERGENCY;
            }

            // Плавное изменение текущего значения к целевому (БЕЗ ПРЫЖКОВ И ПРОВЕРОК МЕРТВОЙ ЗОНЫ)
            if (current_pwm_signed < target_pwm_signed) {
                current_pwm_signed += step;
                if (current_pwm_signed > target_pwm_signed) current_pwm_signed = target_pwm_signed;
            } 
            else if (current_pwm_signed > target_pwm_signed) {
                current_pwm_signed -= step;
                if (current_pwm_signed < target_pwm_signed) current_pwm_signed = target_pwm_signed;
            }

            // Физическое применение сигнала
            bool forward = (current_pwm_signed >= 0);
            int abs_pwm = abs(current_pwm_signed);

            gpio_set_level(MOTOR_DIR_PIN, forward ? DIR_FORWARD_LEVEL : DIR_BACKWARD_LEVEL);
            
            int pwm_to_set = abs_pwm;
            if (INVERT_PWM_SIGNAL) pwm_to_set = 255 - abs_pwm;

            ledc_set_duty(LEDC_MODE, LEDC_CHANNEL, pwm_to_set);
            ledc_update_duty(LEDC_MODE, LEDC_CHANNEL);
        }

        vTaskDelay(pdMS_TO_TICKS(FADE_DELAY_MS));
    }
}

// ---------------------------------------------------------
// ОСНОВНОЙ КОД ПРОГРАММЫ
// ---------------------------------------------------------

void app_main(void)
{
    esp_err_t ret;

    esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
    if (wakeup_reason == ESP_SLEEP_WAKEUP_EXT0) {
        ESP_LOGI(TAG, "Woke up from deep sleep via Touch Button!");
        
        gpio_config_t touch_conf = {
            .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_INPUT,
            .pin_bit_mask = (1ULL << TOUCH_BUTTON_PIN), .pull_down_en = 1, .pull_up_en = 0,
        };
        gpio_config(&touch_conf);

        while(gpio_get_level(TOUCH_BUTTON_PIN) == 1) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    } else {
        ESP_LOGI(TAG, "=== Universal ESP32 Motor Control ===");
        ESP_LOGI(TAG, "System initialization (Cold Boot)...");
    }

    ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    motor_init();
    ESP_LOGI(TAG, "Motor initialized with %d Hz PWM", LEDC_FREQUENCY);

    // Запуск обработчика плавного пуска с высоким приоритетом
    xTaskCreate(motor_fade_task, "motor_fade", 2048, NULL, 6, NULL);

    if (wakeup_reason != ESP_SLEEP_WAKEUP_EXT0) {
        gpio_config_t touch_conf = {
            .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_INPUT,
            .pin_bit_mask = (1ULL << TOUCH_BUTTON_PIN), .pull_down_en = 1, .pull_up_en = 0,
        };
        gpio_config(&touch_conf);
    }
    ESP_LOGI(TAG, "Touch button ready on GPIO %d", TOUCH_BUTTON_PIN);

    ESP_LOGI(TAG, "Running boot indicator (Smooth 1 sec spin)...");
    speed_level = 1; 
    motor_enabled = true;
    vTaskDelay(pdMS_TO_TICKS(1000));
    motor_stop();

    disconnection_start_time = xTaskGetTickCount() * portTICK_PERIOD_MS;

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret != ESP_OK) return;

    ret = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
    if (ret != ESP_OK) return;

    ret = esp_bluedroid_init();
    if (ret != ESP_OK) return;

    ret = esp_bluedroid_enable();
    if (ret != ESP_OK) return;

    ESP_ERROR_CHECK(esp_bt_gap_register_callback(bt_gap_cb));
    ESP_ERROR_CHECK(esp_hidh_init(&(esp_hidh_config_t){
        .callback = hid_host_cb, .event_stack_size = 4096, .callback_arg = NULL,
    }));

    ESP_LOGI(TAG, "Bluetooth initialized. Searching for BT13 remote...");
    start_scan_for_bt13();

    xTaskCreate(connection_monitor_task, "connection_monitor", 2048, NULL, 5, NULL);
    xTaskCreate(temperature_monitor_task, "temperature_monitor", 2048, NULL, 4, NULL);

    while (1) {
        if (is_shutting_down) {
            vTaskDelay(pdMS_TO_TICKS(100)); continue;
        }

        uint32_t current_time = xTaskGetTickCount() * portTICK_PERIOD_MS;

        if (!bt13_connected && disconnection_start_time > 0) {
            if (current_time - disconnection_start_time > AUTO_SLEEP_TIMEOUT_MS) {
                ESP_LOGW(TAG, "No connection for 3 minutes! Auto-sleeping to save battery...");
                enter_deep_sleep(); continue;
            }
        }

        if (intentional_disconnect_flag) {
            intentional_disconnect_flag = false;
            ESP_LOGI(TAG, "Remote turned off by user! Going to Deep Sleep...");
            enter_deep_sleep(); continue;
        }

        if (thermal_critical_active) {
            if (motor_enabled || speed_level != 0) motor_stop_command();
        } else if (thermal_warning_active) {
            if (speed_level > 1) { speed_level = 1; print_motor_status(); } 
            else if (speed_level < -1) { speed_level = -1; print_motor_status(); }
        }

        if (gpio_get_level(TOUCH_BUTTON_PIN) == 1) {
            if (touch_press_start_time == 0) { touch_press_start_time = current_time; } 
            else if (current_time - touch_press_start_time > DEEP_SLEEP_HOLD_TIME_MS) { enter_deep_sleep(); }
        } else {
            touch_press_start_time = 0;
        }

        if (bt_is_long_press_detected && bt_last_long_press_event_time > 0) {
            uint32_t time_since_last_event = current_time - bt_last_long_press_event_time;
            if (time_since_last_event > LONG_PRESS_RELEASE_TIMEOUT_MS) {
                end_long_press(); bt_long_press_button = 0; bt_is_long_press_detected = false;
                bt_long_press_start_time = 0; bt_last_long_press_event_time = 0;
            }
        }
        
        if (bt13_connected && motor_enabled) { led_blink(1, 100); } 
        else if (bt13_connected) { led_blink(1, 500); }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void enter_deep_sleep(void)
{
    is_shutting_down = true; 
    restart_scan_needed = false; 
    
    ESP_LOGI(TAG, "Entering Deep Sleep...");
    
    speed_level = 0; motor_enabled = false;
    
    // При уходе в сон аппаратно глушим мотор мгновенно, минуя плавный пуск
    ledc_set_duty(LEDC_MODE, LEDC_CHANNEL, (INVERT_PWM_SIGNAL ? 255 : 0));
    ledc_update_duty(LEDC_MODE, LEDC_CHANNEL);
    
    led_blink(3, 300);

    rtc_gpio_pullup_dis(TOUCH_BUTTON_PIN);
    rtc_gpio_pulldown_en(TOUCH_BUTTON_PIN);
    esp_sleep_enable_ext0_wakeup(TOUCH_BUTTON_PIN, 1);

    ESP_LOGI(TAG, "Powering down...");
    vTaskDelay(pdMS_TO_TICKS(100)); 
    
    esp_deep_sleep_start();
}

static void motor_init(void)
{
    ledc_timer_config_t ledc_timer = {
        .duty_resolution = LEDC_DUTY_RES, .freq_hz = LEDC_FREQUENCY, .speed_mode = LEDC_MODE,
        .timer_num = LEDC_TIMER, .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    ledc_channel_config_t ledc_channel = {
        .channel = LEDC_CHANNEL, .duty = (INVERT_PWM_SIGNAL ? 255 : 0),
        .gpio_num = MOTOR_SPEED_PIN, .speed_mode = LEDC_MODE, .hpoint = 0, .timer_sel = LEDC_TIMER,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));

    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE, .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << MOTOR_DIR_PIN), .pull_down_en = 0, .pull_up_en = 0,
    };
    gpio_config(&io_conf);

    io_conf.pin_bit_mask = (1ULL << LED_PIN);
    gpio_config(&io_conf);

    gpio_set_level(LED_PIN, 0);
}

static void print_motor_status(void)
{
    if (!motor_enabled || speed_level == 0) {
        ESP_LOGI(TAG, "Target: Stopped");
    } else {
        int actual_pwm = MIN_START_PWM + ((abs(speed_level) - 1) * (255 - MIN_START_PWM) / (max_speed_level - 1));
        int physical_percentage = (actual_pwm * 100) / 255;
        const char* direction = (speed_level > 0) ? "forward" : "backward";
        if (current_temperature == -999.0) {
            ESP_LOGI(TAG, "Target: %s at %d%% (Temp: N/A)", direction, physical_percentage);
        } else {
            ESP_LOGI(TAG, "Target: %s at %d%% (Temp: %.1f C)", direction, physical_percentage, current_temperature);
        }
    }
}

static void short_press_plus(void) {
    if (thermal_critical_active || is_shutting_down) return;
    int limit = thermal_warning_active ? 1 : max_speed_level;
    if (speed_level < limit) { speed_level++; motor_enabled = (speed_level != 0); print_motor_status(); }
}

static void short_press_minus(void) {
    if (thermal_critical_active || is_shutting_down) return;
    int limit = thermal_warning_active ? -1 : -max_speed_level;
    if (speed_level > limit) { speed_level--; motor_enabled = (speed_level != 0); print_motor_status(); }
}

static void start_long_press_plus(void) {
    if (thermal_critical_active || is_shutting_down) return;
    if (!long_press_active) {
        long_press_active = true; speed_level = thermal_warning_active ? 1 : max_speed_level; 
        motor_enabled = true; print_motor_status();
    }
}

static void start_long_press_minus(void) {
    if (thermal_critical_active || is_shutting_down) return;
    if (!long_press_active) {
        long_press_active = true; speed_level = thermal_warning_active ? -1 : -max_speed_level; 
        motor_enabled = true; print_motor_status();
    }
}

static void end_long_press(void) {
    if (long_press_active) {
        long_press_active = false; speed_level = 0; motor_enabled = false; print_motor_status();
    }
}

static void motor_stop_command(void) {
    long_press_active = false; speed_level = 0; motor_enabled = false; print_motor_status();
}

static void motor_stop(void) {
    speed_level = 0; motor_enabled = false; long_press_active = false;
}

static void led_blink(int times, int delay_ms) {
    for (int i = 0; i < times; i++) {
        gpio_set_level(LED_PIN, 1); vTaskDelay(pdMS_TO_TICKS(delay_ms));
        gpio_set_level(LED_PIN, 0); vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

static void start_scan_for_bt13(void) {
    if (scanning_in_progress || bt13_connected || is_shutting_down) return;
    scanning_in_progress = true;
    esp_err_t ret = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 10, 0);
    if (ret != ESP_OK) scanning_in_progress = false;
}

static void bt_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
    switch (event) {
    case ESP_BT_GAP_DISC_RES_EVT:
        if (memcmp(param->disc_res.bda, bt13_addr, ESP_BD_ADDR_LEN) == 0) {
            esp_bt_gap_cancel_discovery();
            if (!is_shutting_down) esp_hidh_dev_open(param->disc_res.bda, ESP_HID_TRANSPORT_BT, 0);
        }
        break;
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) scanning_in_progress = false;
        else if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED) scanning_in_progress = true;
        break;
    
    case ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT:
        ESP_LOGI(TAG, "ACL Disconnect Reason: 0x%x", param->acl_disconn_cmpl_stat.reason);
        if ((param->acl_disconn_cmpl_stat.reason & 0xFF) == 0x13) {
            intentional_disconnect_flag = true;
        }
        break;
    
    default: break;
    }
}

static void hid_host_cb(void *handler_args, const char *event_name, int32_t event_id, void *param) {
    switch (event_id) {
    case 0: 
        if (is_shutting_down) break;
        bt13_connected = true; disconnection_start_time = 0; led_blink(3, 200); break;
    case 1: 
    case 4: 
        if (is_shutting_down) break; 
        bt13_connected = false; 
        disconnection_start_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
        motor_stop(); led_blink(5, 100); 
        restart_scan_needed = true; 
        break;
    case 2: 
        {
            if (is_shutting_down) break;
            esp_hidh_event_data_t *event_data = (esp_hidh_event_data_t *)param;
            if (event_data && event_data->input.data && event_data->input.length >= 2) {
                uint16_t usage = (event_data->input.data[1] << 8) | event_data->input.data[0];
                uint32_t current_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
                bool pressed = (usage != 0);

                if (pressed) {
                    switch (usage) {
                        case HID_USAGE_SHORT_PLUS: short_press_plus(); break;
                        case HID_USAGE_SHORT_MINUS: short_press_minus(); break;
                        case HID_USAGE_STOP: motor_stop_command(); break;
                        case HID_USAGE_LONG_PLUS:
                            if (!bt_is_long_press_detected || bt_long_press_button != usage) {
                                bt_long_press_button = usage; bt_long_press_start_time = current_time;
                                bt_is_long_press_detected = true; start_long_press_plus();
                            }
                            bt_last_long_press_event_time = current_time; break;
                        case HID_USAGE_LONG_MINUS:
                            if (!bt_is_long_press_detected || bt_long_press_button != usage) {
                                bt_long_press_button = usage; bt_long_press_start_time = current_time;
                                bt_is_long_press_detected = true; start_long_press_minus();
                            }
                            bt_last_long_press_event_time = current_time; break;
                    }
                } else {
                    if (bt_is_long_press_detected) {
                        if (current_time - bt_last_long_press_event_time > LONG_PRESS_RELEASE_TIMEOUT_MS) {
                            end_long_press(); bt_long_press_button = 0; bt_is_long_press_detected = false;
                            bt_long_press_start_time = 0; bt_last_long_press_event_time = 0;
                        }
                    }
                }
            }
        }
        break;
    }
}

static void connection_monitor_task(void *pvParameters) {
    while (1) {
        if (is_shutting_down) {
            vTaskDelay(pdMS_TO_TICKS(1000)); continue;
        }

        vTaskDelay(pdMS_TO_TICKS(500));
        uint32_t current_time = xTaskGetTickCount() * portTICK_PERIOD_MS;

        if (restart_scan_needed && !is_shutting_down) {
            restart_scan_needed = false; 
            ESP_LOGW(TAG, "Connection lost accidentally! Starting FAST SCAN...");
            if (!bt13_connected) start_scan_for_bt13();
        }

        if (!bt13_connected && disconnection_start_time > 0) {
            if (current_time - disconnection_start_time >= MOTOR_STOP_TIMEOUT_MS) {
                if (motor_enabled || speed_level != 0) { 
                    motor_stop(); 
                    led_blink(10, 100); 
                }
            }
        }

        static uint32_t last_connection_check = 0;
        if (!bt13_connected && (current_time - last_connection_check > 30000)) {
            start_scan_for_bt13(); last_connection_check = current_time;
        }
        if (bt13_connected) last_connection_check = current_time;
    }
}
