# Hardware notes

Everything here was found while writing Sylkron, on one Waveshare ESP32-S3-Touch-AMOLED-2.06.

## The board
| Part | Detail |
|---|---|
| Chip | ESP32-S3R8, 8 MB octal PSRAM, 32 MB flash |
| Display | 2.06" AMOLED, 410x502, CO5300 over QSPI (driver `esp_lcd_sh8601`). Areas sent to it must start and end on even pixels |
| Touch | FT3168, driven as FT5x06. I2C, INT GPIO38, RST GPIO9 |
| Power | AXP2101 at I2C 0x34 |
| Clock | PCF85063 at I2C 0x51 |
| Motion | QMI8658A at I2C 0x6B. Lying face up it reads about -1 g on Z |
| Sound | ES8311 with speaker. The ES7210 microphones are not used |
| I2C | SDA GPIO15, SCL GPIO14 |
| Buttons | PWR = GPIO10 (high when pressed), BOOT = GPIO0 (low when pressed) |
| USB | Built-in USB serial of the ESP32-S3 |

## Problems already solved
- **Black lines on the screen, "Failed to allocate priv TX buffer":** put the draw buffer in internal DMA memory *and* use `lvgl_port_add_disp()` instead of the `_rgb` version. Both are needed. Objects of LVGL live in PSRAM.
- **Battery drain after the first sound:** the board package switched on the microphone channel with the speaker and never off again. An active I2S channel keeps the chip from sleeping. Check with the console command `locks`: `i2s_driver` must be 0 after a sound.
- **Charging stops at random:** the charger expects a temperature sensor that this board does not have. Clear bit 1 of AXP2101 register 0x30.
- **Short sounds are not heard:** the amplifier needs about 60 ms of silence first, and must stay open until the sound has been played.
- **No light sleep over USB:** while the cable is in, the chip stays awake. Judge battery life only without the cable.
- **Steps:** the pedometer inside the QMI8658 never counted on this board, so `steps.c` counts from the raw acceleration.
- **The accelerometer sometimes stops:** cause unknown. `hw_imu_fifo()` starts it again.
- **Little internal memory:** WiFi needs about 70 KB while it is on, so it is loaded only when needed.
- **LVGL gestures:** a swipe goes only to the first parent without `GESTURE_BUBBLE`. Here everything bubbles up to the screen object.

## Console
Open the USB serial port (115200) with DTR on and RTS off; other settings restart the watch. Some commands: `snap` (screenshot), `tile 0`, `app 5`, `imu`, `steprec` (the last 30 minutes of movement), `batlog`, `locks`, `mem`, `pmu`, `sounds`.
