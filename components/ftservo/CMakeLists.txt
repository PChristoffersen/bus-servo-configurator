# FTServo_Arduino/ contains unmodified sources from
# https://github.com/ftservo/FTServo_Arduino (MIT, see FTServo_Arduino/LICENSE).
# The Arduino specific SCSerial class is replaced by the ESP-IDF
# implementation in SCSerial.cpp / include/SCSerial.h.
idf_component_register(
    SRCS
        "SCSerial.cpp"
        "FTServo_Arduino/src/SCS.cpp"
        "FTServo_Arduino/src/SCSCL.cpp"
        "FTServo_Arduino/src/SMS_STS.cpp"
        "FTServo_Arduino/src/HLSCL.cpp"
    INCLUDE_DIRS
        "include"
        "FTServo_Arduino/src"
    REQUIRES
        esp_driver_uart
        freertos
    PRIV_REQUIRES
        log
)
