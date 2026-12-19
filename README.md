# Alarm do garażu wolnostojącego – Design Laboratory

Oprogramowanie prototypu alarmu stacjonarnego. ESP32, język C i ESP-IDF 6.1.

## Połączenia

- GPIO21 (SDA), GPIO22 (SCL): PCF8574 (0x20) i OLED SSD1306 (0x3C).
- GPIO27: wyjście czujnika PIR.
- GPIO25: tranzystor sterujący buzzerem.
- 3,3 V: zasilanie peryferiów. Moduł UPS 5 V zasila VIN i GND płytki ESP32.

Klawiatura 4 × 4 jest podłączona do PCF8574. Rzędy od góry: P7, P6, P5, P4; kolumny od lewej: P3, P2, P1, P0.

## Kompilacja

W aktywnym środowisku ESP-IDF:

```sh
idf.py set-target esp32
idf.py build
idf.py -p PORT flash monitor
```

Wstaw właściwy port szeregowy. Przed wgraniem zmień demonstracyjne kody PIN w `main/alarm_core.h`. W tym repozytorium PIN-y są przykładowe.

## Działanie

Po 60 s stabilizacji PIR poprawny kod uzbraja urządzenie (15 s na wyjście). Ruch w czuwaniu rozpoczyna 30 s na rozbrojenie. Trzeci błędny kod uruchamia alarm. OLED gaśnie w czuwaniu. Po rozbrojeniu, bez aktywnego profilu, 2137# uruchamia głęboki sen; EN/RESET wznawia pracę.

## Dokumentacja narzędzi

[ESP-IDF Programming Guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/)
