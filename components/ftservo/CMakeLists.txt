# FTServo_Arduino/ contains unmodified sources from
# https://github.com/ftservo/FTServo_Arduino (MIT, see FTServo_Arduino/LICENSE).
# The Arduino specific SCSerial class is replaced by the ESP-IDF
# implementation in SCSerial.cpp / include/SCSerial.h.
# SMS_STS_Ex.cpp / include/SMS_STS_Ex.h add register map and protocol
# helpers for SMS/STS servos on top of the unmodified upstream classes.
# SCSPacket.cpp / include/SCSPacket.h passively decode observed bus traffic.
idf_component_register(
    SRCS
        "SCSPacket.cpp"
        "SCSerial.cpp"
        "SMS_STS_Ex.cpp"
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
