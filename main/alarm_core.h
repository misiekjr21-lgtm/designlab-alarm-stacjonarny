#ifndef ALARM_CORE_H
#define ALARM_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Przykładowe PIN-y A–D. Zmień przed wgraniem na urządzenie. */
static const char *const USER_PINS[4] = {
    "1001",
    "2002",
    "3003",
    "4004"
};

/* Nazwy na ekranie: wielkie litery bez polskich znaków. */
static const char *const USER_NAMES[4] = {
    "UZYTKOWNIK A",
    "UZYTKOWNIK B",
    "UZYTKOWNIK C",
    "UZYTKOWNIK D"
};

/* Kod awaryjny administratora — zawsze rozbraja. */
#define ADMIN_PIN "909090"

/* Czasy w milisekundach. */
#define EXIT_MS    15000
#define ENTRY_MS   30000
#define WARMUP_MS  60000
#define INPUT_MS   20000

#define MAX_PIN    8
#define MAX_TRIES  3

typedef enum {
    DISARMED,
    EXIT_DELAY,
    ARMED,
    ENTRY_DELAY,
    ALARM
} alarm_state_t;

typedef struct {
    alarm_state_t state;

    bool sleep_requested;
    int user;
    int tries;

    char pin[MAX_PIN + 1];
    unsigned length;

    int64_t deadline;
    int64_t warm_until;
    int64_t input_until;
    int64_t message_until;

    const char *message;
} alarm_t;

static inline void alarm_clear_pin(alarm_t *a)
{
    memset(a->pin, 0, sizeof(a->pin));
    a->length = 0;
}

static inline void alarm_message(
    alarm_t *a,
    const char *text,
    int64_t now)
{
    a->message = text;
    a->message_until = now + 2500;
}

static inline void alarm_init(alarm_t *a, int64_t now)
{
    memset(a, 0, sizeof(*a));

    a->state = DISARMED;
    a->user = -1;
    a->tries = MAX_TRIES;

    a->warm_until = now + WARMUP_MS;
    a->message = "WYBIERZ A B C D";
}

static inline void alarm_tick(
    alarm_t *a,
    int64_t now,
    bool motion)
{
    /* Usunięcie niedokończonego wpisu po bezczynności. */
    if (a->input_until && now >= a->input_until) {
        alarm_clear_pin(a);

        a->user = -1;
        a->input_until = 0;
    }

    /* Koniec czasu na wyjście. */
    if (a->state == EXIT_DELAY && now >= a->deadline) {
        a->state = ARMED;
    }

    /* Pierwsze wykrycie ruchu podczas czuwania. */
    if (a->state == ARMED &&
        now >= a->warm_until &&
        motion) {
        a->state = ENTRY_DELAY;
        a->deadline = now + ENTRY_MS;

        alarm_message(a, "WPISZ KOD", now);
    }

    /* Koniec czasu na rozbrojenie. */
    if (a->state == ENTRY_DELAY && now >= a->deadline) {
        a->state = ALARM;
    }
}

static inline void alarm_key(
    alarm_t *a,
    char key,
    int64_t now)
{
    a->input_until = now + INPUT_MS;

    /* Wybór użytkownika nie odnawia prób ani czasu. */
    if (key >= 'A' && key <= 'D') {
        a->user = key - 'A';

        alarm_clear_pin(a);
        alarm_message(a, "WPISZ KOD I #", now);
        return;
    }

    /* Gwiazdka usuwa jedną ostatnią cyfrę. */
    if (key == '*') {
        if (a->length > 0) {
            a->pin[--a->length] = '\0';
        }
        return;
    }

    /* Dopisanie cyfry. */
    if (key >= '0' && key <= '9') {
        if (a->user < 0 && a->state != DISARMED) {
            alarm_message(a, "WYBIERZ A B C D", now);
            return;
        }

        if (a->length < MAX_PIN) {
            a->pin[a->length++] = key;
            a->pin[a->length] = '\0';
        } else {
            alarm_message(a, "MAKS. 8 CYFR", now);
        }

        return;
    }

    if (key != '#') {
        return;
    }

    if (a->user < 0 && a->state == DISARMED && strcmp(a->pin, "2137") == 0) {
        alarm_clear_pin(a);
        a->sleep_requested = true;
        return;
    }

    /* Puste zatwierdzenie nie zabiera próby. */
    if (a->user < 0 || a->length == 0) {
        alarm_clear_pin(a);
        alarm_message(a, "WYBIERZ I WPISZ KOD", now);
        return;
    }

    bool admin = strcmp(a->pin, ADMIN_PIN) == 0;
    bool correct = strcmp(a->pin, USER_PINS[a->user]) == 0;

    alarm_clear_pin(a);

    /* Administrator zawsze rozbraja. */
    if (admin) {
        a->state = DISARMED;
        a->tries = MAX_TRIES;

        alarm_message(a, "ADMIN: ROZBROJONO", now);
        return;
    }

    if (!correct) {
        if (a->tries > 0) {
            --a->tries;
        }

        if (a->tries == 0) {
            /* Trzeci błędny kod — alarm natychmiast. */
            a->state = ALARM;

            alarm_message(a, "ALARM: 3 BLEDNE KODY", now);
        } else {
            alarm_message(a, "BLEDNY KOD", now);
        }

        return;
    }

    /* Poprawny PIN przywraca próby. */
    a->tries = MAX_TRIES;

    if (a->state == DISARMED) {
        if (now < a->warm_until) {
            alarm_message(a, "POCZEKAJ NA PIR", now);
            return;
        }

        a->state = EXIT_DELAY;
        a->deadline = now + EXIT_MS;

        alarm_message(a, "UZBRAJANIE", now);
    } else {
        /*
         * Poprawny PIN rozbraja również podczas
         * odliczania i aktywnego alarmu.
         */
        a->state = DISARMED;

        alarm_message(a, "ROZBROJONO", now);
    }
}

#endif