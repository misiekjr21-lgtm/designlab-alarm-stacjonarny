#include <stdio.h>
#include <stdatomic.h>

#include "alarm_core.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"

#include "nvs_flash.h"
#include "nvs.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Dotychczasowe połączenia. */
#define PIR_PIN      GPIO_NUM_27
#define BUZZER_PIN   GPIO_NUM_25
#define SDA_PIN      GPIO_NUM_21
#define SCL_PIN      GPIO_NUM_22
#define PCF_ADDRESS  0x20

static const char *TAG = "ALARM";

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t pcf;
static i2c_master_dev_handle_t oled;

static nvs_handle_t storage;
static atomic_bool sound = false;

/* Bufor obrazu i kopia ostatnio wysłanych wierszy. */
static uint8_t frame[1025];
static uint8_t sent_frame[1024];
static bool sent_valid[8];
static bool oled_off;

/* Czcionka 5x7: cyfry 0–9, następnie litery A–Z. */
static const uint8_t glyphs[36][5] = {
    {0x3e,0x51,0x49,0x45,0x3e},
    {0x00,0x42,0x7f,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4b,0x31},
    {0x18,0x14,0x12,0x7f,0x10},
    {0x27,0x45,0x45,0x45,0x39},
    {0x3c,0x4a,0x49,0x49,0x30},
    {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1e},

    {0x7e,0x11,0x11,0x11,0x7e},
    {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22},
    {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41},
    {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a},
    {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00},
    {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41},
    {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f},
    {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e},
    {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e},
    {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f},
    {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f},
    {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},
    {0x61,0x51,0x49,0x45,0x43}
};

/* Wpisanie tekstu do wybranego wiersza bufora OLED. */
static void oled_line(int page, const char *text)
{
    for (int x = 0; *text && x <= 122; ++text, x += 6) {
        uint8_t glyph[5] = {0};

        if (*text >= '0' && *text <= '9') {
            memcpy(glyph, glyphs[*text - '0'], 5);
        } else if (*text >= 'A' && *text <= 'Z') {
            memcpy(glyph, glyphs[10 + *text - 'A'], 5);
        } else if (*text == '*') {
            glyph[0] = 0x14;
            glyph[1] = 0x08;
            glyph[2] = 0x3e;
            glyph[3] = 0x08;
            glyph[4] = 0x14;
        } else if (*text == '#') {
            glyph[0] = 0x14;
            glyph[1] = 0x7f;
            glyph[2] = 0x14;
            glyph[3] = 0x7f;
            glyph[4] = 0x14;
        } else if (*text == ':') {
            glyph[2] = 0x24;
        } else if (*text == '!') {
            glyph[2] = 0x5f;
        } else if (*text == '-') {
            memset(glyph, 0x08, 5);
        } else if (*text == '/') {
            glyph[0] = 0x20;
            glyph[1] = 0x10;
            glyph[2] = 0x08;
            glyph[3] = 0x04;
            glyph[4] = 0x02;
        }

        memcpy(&frame[1 + page * 128 + x], glyph, 5);
    }
}

static esp_err_t add_device(
    int address,
    i2c_master_dev_handle_t *handle)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 100000
    };

    return i2c_master_bus_add_device(bus, &config, handle);
}

static esp_err_t oled_start(void)
{
    oled_off = false;
    memset(sent_valid, 0, sizeof(sent_valid));

    if (!oled) {
        int address = 0x3c;

        if (i2c_master_probe(bus, address, 20) != ESP_OK) {
            address = 0x3d;
        }

        if (i2c_master_probe(bus, address, 20) != ESP_OK) {
            return ESP_ERR_NOT_FOUND;
        }

        esp_err_t result = add_device(address, &oled);

        if (result != ESP_OK) {
            return result;
        }
    }

    const uint8_t init[] = {
        0x00,
        0xae,
        0xd5, 0x80,
        0xa8, 0x3f,
        0xd3, 0x00,
        0x40,
        0x8d, 0x14,
        0x20, 0x00,
        0xa1,
        0xc8,
        0xda, 0x12,
        0x81, 0x7f,
        0xd9, 0xf1,
        0xdb, 0x40,
        0xa4,
        0xa6,
        0x2e,
        0xaf
    };

    return i2c_master_transmit(
        oled, init, sizeof(init), 40);
}

static int seconds_left(int64_t end, int64_t now)
{
    if (end <= now) {
        return 0;
    }

    return (int)((end - now + 999) / 1000);
}

/*
 * Przygotowanie obrazu i wysłanie najwyżej jednego
 * zmienionego wiersza. Pomiędzy wierszami program
 * ponownie odczytuje klawiaturę i PIR.
 */
static esp_err_t update_screen(
    const alarm_t *a,
    int64_t now,
    bool motion,
    bool keypad_ok,
    bool memory_ok)
{
    static const char *states[] = {
        "ROZBROJONY",
        "UZBRAJANIE",
        "CZUWANIE",
        "WYKRYTO RUCH",
        "ALARM!"
    };

    const bool blank = a->state == ARMED && a->input_until == 0;
    if (blank != oled_off) {
        const uint8_t power[] = {
            0x00, blank ? 0xae : 0xaf
        };
        esp_err_t result = i2c_master_transmit(
            oled, power, sizeof(power), 30);
        if (result != ESP_OK) {
            return result;
        }
        oled_off = blank;
    }

    char text[32];
    char mask[MAX_PIN + 1];

    memset(frame, 0, sizeof(frame));
    frame[0] = 0x40;

    oled_line(0, states[a->state]);

    if (a->state == ENTRY_DELAY) {
        snprintf(
            text, sizeof(text),
            "ALARM ZA: %02d S",
            seconds_left(a->deadline, now));
    } else if (a->state == EXIT_DELAY) {
        snprintf(
            text, sizeof(text),
            "WYJSCIE: %02d S",
            seconds_left(a->deadline, now));
    } else if (a->state == ALARM) {
        snprintf(
            text, sizeof(text),
            "WPISZ KOD I #");
    } else if (now < a->warm_until) {
        snprintf(
            text, sizeof(text),
            "START PIR: %02d S",
            seconds_left(a->warm_until, now));
    } else {
        snprintf(
            text, sizeof(text),
            "PIR: %s",
            motion ? "RUCH" : "SPOCZYNEK");
    }

    oled_line(1, text);

    oled_line(
        2,
        a->user >= 0
            ? USER_NAMES[a->user]
            : "WYBIERZ A B C D");

    memset(mask, '*', a->length);
    mask[a->length] = '\0';

    snprintf(text, sizeof(text), "PIN: %s", mask);
    oled_line(3, text);

    snprintf(
        text, sizeof(text),
        "CYFR: %u  PROBY: %d",
        a->length, a->tries);

    oled_line(4, text);
    oled_line(5, "* KASUJ   # POTWIERDZ");

    if (!memory_ok) {
        oled_line(6, "BLAD PAMIECI NVS");
    } else if (!keypad_ok) {
        oled_line(6, "BLAD KLAWIATURY I2C");
    } else if (now < a->message_until) {
        oled_line(6, a->message);
    } else {
        oled_line(
            6,
            a->state == DISARMED
                ? "KOD I # : UZBROJ"
                : "KOD I # : ROZBROJ");
    }

    oled_line(7, "ALARM STACJONARNY");

    for (int page = 0; page < 8; ++page) {
        const uint8_t *pixels = &frame[1 + page * 128];

        if (sent_valid[page] &&
            memcmp(&sent_frame[page * 128], pixels, 128) == 0) {
            continue;
        }

        const uint8_t area[] = {
            0x00,
            0x21, 0x00, 0x7f,
            0x22, (uint8_t)page, (uint8_t)page
        };

        uint8_t data[129];
        data[0] = 0x40;

        memcpy(data + 1, pixels, 128);

        esp_err_t result = i2c_master_transmit(
            oled, area, sizeof(area), 30);

        if (result == ESP_OK) {
            result = i2c_master_transmit(
                oled, data, sizeof(data), 30);
        }

        if (result == ESP_OK) {
            memcpy(&sent_frame[page * 128], pixels, 128);
            sent_valid[page] = true;
        } else {
            memset(sent_valid, 0, sizeof(sent_valid));
        }

        return result;
    }

    return ESP_OK;
}

/*
 * Sprawdzona mapa klawiatury:
 *
 *         P3 P2 P1 P0
 * P7       1  2  3  A
 * P6       4  5  6  B
 * P5       7  8  9  C
 * P4       *  0  #  D
 *
 * INT pozostaje wolny.
 *
 * Wynik:
 * -1: brak klawisza
 * -2: kilka klawiszy lub nieprawidłowa para
 * pozostałe: znak klawisza
 */
static esp_err_t scan_keyboard(int *key)
{
    const uint8_t release = 0xff;

    int pair = -1;
    esp_err_t result = ESP_OK;

    for (int driven = 0; driven < 8; ++driven) {
        uint8_t output =
            (uint8_t)(0xffu ^ (1u << driven));

        uint8_t input = 0xff;

        result = i2c_master_transmit(
            pcf, &release, 1, 20);

        if (result != ESP_OK) {
            break;
        }

        result = i2c_master_transmit(
            pcf, &output, 1, 20);

        if (result != ESP_OK) {
            break;
        }

        esp_rom_delay_us(500);

        result = i2c_master_receive(
            pcf, &input, 1, 20);

        if (result != ESP_OK) {
            break;
        }

        for (int other = 0; other < 8; ++other) {
            if (other == driven ||
                (input & (1u << other))) {
                continue;
            }

            int low = driven < other ? driven : other;
            int high = driven < other ? other : driven;
            int current = low * 8 + high;

            if (pair == -1) {
                pair = current;
            } else if (pair != current) {
                pair = -2;
            }
        }
    }

    esp_err_t release_result =
        i2c_master_transmit(pcf, &release, 1, 20);

    if (result == ESP_OK) {
        result = release_result;
    }

    *key = pair;

    if (pair >= 0) {
        int low = pair / 8;
        int high = pair % 8;

        static const char layout[4][4] = {
            {'1', '2', '3', 'A'},
            {'4', '5', '6', 'B'},
            {'7', '8', '9', 'C'},
            {'*', '0', '#', 'D'}
        };

        *key = (low < 4 && high >= 4)
            ? layout[7 - high][3 - low]
            : -2;
    }

    return result;
}

/* Osobne zadanie utrzymuje rytm buzzera. */
static void buzzer_task(void *argument)
{
    (void)argument;

    TickType_t delay = pdMS_TO_TICKS(10);

    if (delay < 1) {
        delay = 1;
    }

    for (;;) {
        bool on =
            atomic_load(&sound) &&
            ((esp_timer_get_time() / 50000) % 2 == 0);

        gpio_set_level(BUZZER_PIN, on);
        vTaskDelay(delay);
    }
}

/* Do pamięci trafiają stan i próby, a nie wpisywany PIN. */
static uint32_t pack_state(const alarm_t *a)
{
    return 0xa1000000u
        | ((uint32_t)a->state << 8)
        | (uint32_t)a->tries;
}

void app_main(void)
{
    gpio_set_level(BUZZER_PIN, 0);

    const gpio_config_t output_config = {
        .pin_bit_mask = 1ULL << BUZZER_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };

    ESP_ERROR_CHECK(gpio_config(&output_config));
    ESP_ERROR_CHECK(gpio_set_level(BUZZER_PIN, 0));

    gpio_deep_sleep_hold_dis();
    ESP_ERROR_CHECK(gpio_hold_dis(BUZZER_PIN));

    const gpio_config_t input_config = {
        .pin_bit_mask = 1ULL << PIR_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };

    ESP_ERROR_CHECK(gpio_config(&input_config));

    ESP_ERROR_CHECK(nvs_flash_init());

    ESP_ERROR_CHECK(
        nvs_open(
            "alarm_offline",
            NVS_READWRITE,
            &storage));

    alarm_t alarm;
    alarm_init(&alarm, esp_timer_get_time() / 1000);

    uint32_t saved = 0;

    esp_err_t read_result =
        nvs_get_u32(storage, "state_v1", &saved);

    if (read_result == ESP_OK &&
        (saved & 0xffff0000u) == 0xa1000000u &&
        ((saved >> 8) & 0xff) <= ALARM &&
        (saved & 0xff) <= MAX_TRIES) {

        alarm.tries = (int)(saved & 0xff);

        /*
         * Restart podczas uzbrajania, czuwania,
         * odliczania lub alarmu uruchamia alarm.
         */
        if (((saved >> 8) & 0xff) != DISARMED ||
            alarm.tries == 0) {
            alarm.state = ALARM;
        }
    } else if (read_result != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Nieprawidlowy zapis stanu NVS");
        alarm.state = ALARM;
    }

    atomic_store(&sound, alarm.state == ALARM);

    BaseType_t task_result = xTaskCreate(
        buzzer_task,
        "buzzer",
        2048,
        NULL,
        5,
        NULL);

    ESP_ERROR_CHECK(
        task_result == pdPASS
            ? ESP_OK
            : ESP_ERR_NO_MEM);

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = SDA_PIN,
        .scl_io_num = SCL_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true
    };

    ESP_ERROR_CHECK(
        i2c_new_master_bus(&bus_config, &bus));

    ESP_ERROR_CHECK(
        add_device(PCF_ADDRESS, &pcf));

    bool oled_ok = oled_start() == ESP_OK;
    bool keypad_ok = false;
    bool memory_ok = true;

    int candidate = -2;
    int stable = -2;
    bool released = false;

    int64_t candidate_at = 0;
    int64_t next_scan = 0;
    int64_t next_screen = 0;
    int64_t next_oled_retry = 0;
    int64_t next_save = 0;
    int64_t next_log = 0;

    ESP_LOGI(
        TAG,
        "Start alarmu. Trzeci bledny kod uruchamia alarm.");

    ESP_LOGI(
        TAG,
        "Mapa klawiatury gotowa. Stabilizacja PIR: 60 s.");


    for (;;) {
        int64_t now = esp_timer_get_time() / 1000;
        bool motion = gpio_get_level(PIR_PIN);

        alarm_tick(&alarm, now, motion);

        if (now >= next_scan) {
            int raw = -2;

            esp_err_t result = scan_keyboard(&raw);

            now = esp_timer_get_time() / 1000;
            motion = gpio_get_level(PIR_PIN);

            alarm_tick(&alarm, now, motion);

            if (result != ESP_OK) {
                if (keypad_ok) {
                    ESP_LOGE(
                        TAG,
                        "Klawiatura: %s",
                        esp_err_to_name(result));
                }

                keypad_ok = false;
                released = false;
                candidate = -2;
                stable = -2;

                alarm_clear_pin(&alarm);
                next_scan = now + 250;
            } else {
                keypad_ok = true;
                next_scan = now + 10;

                if (raw != candidate) {
                    candidate = raw;
                    candidate_at = now;
                }

                /* Odfiltrowanie drgań styków. */
                if (now - candidate_at >= 30 &&
                    stable != candidate) {

                    stable = candidate;

                    if (stable == -1) {
                        released = true;
                    } else if (stable == -2) {
                        released = false;

                        alarm_message(
                            &alarm,
                            "JEDEN KLAWISZ NARAZ",
                            now);
                    } else if (released) {
                        alarm_key(
                            &alarm,
                            (char)stable,
                            now);

                        released = false;
                    }
                }
            }
        }

        atomic_store(
            &sound,
            alarm.state == ALARM);

        uint32_t value = pack_state(&alarm);

        if (value != saved && now >= next_save) {
            esp_err_t result = nvs_set_u32(
                storage,
                "state_v1",
                value);

            if (result == ESP_OK) {
                result = nvs_commit(storage);
            }

            memory_ok = result == ESP_OK;

            if (memory_ok) {
                saved = value;
            } else {
                ESP_LOGE(
                    TAG,
                    "Zapis stanu: %s",
                    esp_err_to_name(result));

                next_save = now + 3000;
            }
        }

        atomic_store(&sound, alarm.state == ALARM);

        if (alarm.sleep_requested) {
            alarm.sleep_requested = false;
            const uint8_t display_off[] = {0x00, 0xae};
            if (memory_ok && saved == value && oled_ok &&
                i2c_master_transmit(oled, display_off, sizeof(display_off), 30) == ESP_OK) {
                gpio_set_level(BUZZER_PIN, 0);
                if (gpio_hold_en(BUZZER_PIN) == ESP_OK) {
                    gpio_deep_sleep_hold_en();
                    ESP_LOGI(TAG, "Gleboki sen. Uruchom ponownie przez EN.");
                    esp_deep_sleep_start();
                }
                oled_ok = false;
            }
            alarm_message(&alarm, "BLAD WYLACZANIA", now);
        }

        if (!oled_ok && now >= next_oled_retry) {
            oled_ok = oled_start() == ESP_OK;
            next_oled_retry = now + 3000;

            if (!oled_ok) {
                ESP_LOGW(
                    TAG,
                    "Brak OLED. Alarm nadal pracuje.");
            }
        }

        if (oled_ok && now >= next_screen) {
            oled_ok = update_screen(
                &alarm,
                now,
                motion,
                keypad_ok,
                memory_ok) == ESP_OK;

            next_screen = now + 10;
        }

        if (now >= next_log) {
            ESP_LOGI(
                TAG,
                "stan=%d PIR=%d uzytkownik=%c "
                "proby=%d OLED=%s PCF=%s NVS=%s",
                alarm.state,
                motion,
                alarm.user < 0 ? '-' : 'A' + alarm.user,
                alarm.tries,
                oled_ok ? "OK" : "BLAD",
                keypad_ok ? "OK" : "BLAD",
                memory_ok ? "OK" : "BLAD");

            next_log = now + 2000;
        }

        vTaskDelay(1);
    }
}
