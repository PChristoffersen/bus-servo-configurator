set(WEB_DIR "${CMAKE_CURRENT_LIST_DIR}/../web")
set(WEB_DIST "${WEB_DIR}/dist/index.html")
set(WEB_FAVICON "${WEB_DIR}/public/favicon.ico")
set(WEB_PACKAGE_JSON "${WEB_DIR}/package.json")
set(WEB_PACKAGE_LOCK "${WEB_DIR}/package-lock.json")
set(WEB_NPM_STAMP "${WEB_DIR}/node_modules/.cmake-package-hash")

find_program(NPM_EXECUTABLE npm REQUIRED)

file(SHA256 "${WEB_PACKAGE_JSON}" WEB_PACKAGE_JSON_HASH)
file(SHA256 "${WEB_PACKAGE_LOCK}" WEB_PACKAGE_LOCK_HASH)
string(SHA256 WEB_DEPENDENCY_HASH "${WEB_PACKAGE_JSON_HASH};${WEB_PACKAGE_LOCK_HASH}")

set(WEB_INSTALL_REQUIRED TRUE)
if(EXISTS "${WEB_NPM_STAMP}")
    file(READ "${WEB_NPM_STAMP}" WEB_INSTALLED_DEPENDENCY_HASH)
    string(STRIP "${WEB_INSTALLED_DEPENDENCY_HASH}" WEB_INSTALLED_DEPENDENCY_HASH)
    if(WEB_INSTALLED_DEPENDENCY_HASH STREQUAL WEB_DEPENDENCY_HASH)
        set(WEB_INSTALL_REQUIRED FALSE)
    endif()
endif()

if(WEB_INSTALL_REQUIRED OR NOT EXISTS "${WEB_DIR}/node_modules/.bin/vite")
    execute_process(
        COMMAND "${NPM_EXECUTABLE}" ci
        WORKING_DIRECTORY "${WEB_DIR}"
        RESULT_VARIABLE WEB_INSTALL_RESULT
    )
    if(NOT "${WEB_INSTALL_RESULT}" STREQUAL "0")
        message(FATAL_ERROR "Installing Svelte dependencies with npm ci failed: ${WEB_INSTALL_RESULT}")
    endif()
    file(WRITE "${WEB_NPM_STAMP}" "${WEB_DEPENDENCY_HASH}\n")
endif()

file(GLOB_RECURSE WEB_SOURCE_FILES LIST_DIRECTORIES false "${WEB_DIR}/src/*")
list(APPEND WEB_SOURCE_FILES
    "${WEB_DIR}/index.html"
    "${WEB_DIR}/vite.config.js"
    "${WEB_DIR}/svelte.config.js"
    "${WEB_DIR}/tsconfig.json"
    "${WEB_FAVICON}"
    "${WEB_PACKAGE_JSON}"
    "${WEB_PACKAGE_LOCK}"
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${WEB_SOURCE_FILES})

execute_process(
    COMMAND "${NPM_EXECUTABLE}" run build
    WORKING_DIRECTORY "${WEB_DIR}"
    RESULT_VARIABLE WEB_BUILD_RESULT
)
if(NOT "${WEB_BUILD_RESULT}" STREQUAL "0")
    message(FATAL_ERROR "Building the Svelte app with npm run build failed: ${WEB_BUILD_RESULT}")
endif()

idf_component_register(
    SRCS 
        "board.cpp"
        "bus_mode.cpp"
        "button.cpp"
        "console.cpp"
        "display.cpp"
        "idle_manager.cpp"
        "main.cpp"
        "servo.cpp"
        "status_led.cpp"
        "telemetry_history.cpp"
        "packet_log.cpp"
        "web_server.cpp"
        "wifi.cpp"
    EMBED_TXTFILES
        "${WEB_DIST}"
    EMBED_FILES
        "${WEB_FAVICON}"
    # Public dependencies
    REQUIRES
        esp_common
        esp_driver_i2c
        esp_driver_uart
        hal
        soc
    # Private dependencies
    PRIV_REQUIRES
        app_update
        console
        button
        esp_event
        esp_http_server
        mdns
        cjson
        esp_netif
        esp_timer
        esp_wifi
        led_strip
        spi_flash
        nvs_flash
        u8g2
        esp-feetech-sts
    INCLUDE_DIRS 
        ""
)
