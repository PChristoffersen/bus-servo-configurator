# Vendored FTServo_Arduino

Files in this directory are copied unmodified from
https://github.com/ftservo/FTServo_Arduino and are licensed under the MIT
license in [LICENSE](LICENSE).

`src/SCSerial.h` / `src/SCSerial.cpp` are intentionally not copied. The
Arduino `HardwareSerial` based implementation is replaced by the ESP-IDF UART
implementation in `../include/SCSerial.h` and `../SCSerial.cpp`.
