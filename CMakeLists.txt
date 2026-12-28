cmake_minimum_required(VERSION 3.25)

project(kde_bluetooth_smartlocker VERSION 0.20.5 LANGUAGES CXX)

include(CTest)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.0 REQUIRED COMPONENTS Core DBus Qml Test)

add_library(smartlocker-state-machine STATIC)
target_compile_features(smartlocker-state-machine PUBLIC cxx_std_20)
target_include_directories(smartlocker-state-machine PUBLIC include)
target_sources(smartlocker-state-machine PRIVATE src/state_machine.cpp src/device_spec.cpp)
target_compile_options(smartlocker-state-machine PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kde-bluetooth-smartlocker
    src/main.cpp
    src/daemon.cpp
    src/bluez_monitor.cpp
    src/config.cpp
    include/smartlocker/daemon.hpp
    include/smartlocker/bluez_monitor.hpp
    include/smartlocker/config.hpp
)
target_link_libraries(kde-bluetooth-smartlocker PRIVATE Qt6::Core Qt6::DBus smartlocker-state-machine)
target_compile_options(kde-bluetooth-smartlocker PRIVATE -Wall -Wextra -Wpedantic -Werror)
install(TARGETS kde-bluetooth-smartlocker RUNTIME DESTINATION bin)
add_library(smartlocker-qml-plugin MODULE src/qml_plugin.cpp)
target_link_libraries(smartlocker-qml-plugin PRIVATE Qt6::Core Qt6::DBus Qt6::Qml)
target_compile_options(smartlocker-qml-plugin PRIVATE -Wall -Wextra -Wpedantic -Werror)
set_target_properties(smartlocker-qml-plugin PROPERTIES LIBRARY_OUTPUT_NAME smartlockerqml)
# Install the QML module under the Qt QML import tree (${QT6_INSTALL_QML},
# normally "lib/qt-6/qml"). Plasma/Qt only resolve `import org.kde.smartlocker`
# when the matching URI directory lives beneath a QML import root; a plasmoid's
# own contents/ui is NOT an import root, so keeping the plugin there makes the
# import fail at runtime with "module \"org.kde.smartlocker\" is not installed".
install(TARGETS smartlocker-qml-plugin LIBRARY DESTINATION ${QT6_INSTALL_QML}/org/kde/smartlocker)
install(FILES plasmoid/qml/org/kde/smartlocker/qmldir DESTINATION ${QT6_INSTALL_QML}/org/kde/smartlocker)
configure_file(systemd/kde-bluetooth-smartlocker.service.in kde-bluetooth-smartlocker.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kde-bluetooth-smartlocker.service DESTINATION lib/systemd/user)
configure_file(systemd/org.kde.SmartLocker1.service.in org.kde.SmartLocker1.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.kde.SmartLocker1.service DESTINATION share/dbus-1/services)
install(FILES plasmoid/metadata.json DESTINATION share/plasma/plasmoids/org.kde.smartlocker)
install(DIRECTORY plasmoid/contents DESTINATION share/plasma/plasmoids/org.kde.smartlocker)
install(DIRECTORY examples/quickshell DESTINATION share/kde-bluetooth-smartlocker/examples)
install(DIRECTORY dms-plugin DESTINATION share/kde-bluetooth-smartlocker)
install(FILES completions/bash/kde-bluetooth-smartlocker DESTINATION share/bash-completion/completions)
install(FILES completions/zsh/_kde-bluetooth-smartlocker DESTINATION share/zsh/site-functions)

if(BUILD_TESTING)
    add_executable(state-machine-test tests/state_machine_test.cpp)
    target_link_libraries(state-machine-test PRIVATE smartlocker-state-machine)
    target_compile_options(state-machine-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME state-machine-test COMMAND state-machine-test)
    add_executable(bluez-monitor-test
        tests/bluez_monitor_test.cpp
        src/bluez_monitor.cpp
        src/device_spec.cpp
        include/smartlocker/bluez_monitor.hpp
        include/smartlocker/bluez_types.hpp
        include/smartlocker/device_spec.hpp
    )
    set_target_properties(bluez-monitor-test PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_link_libraries(bluez-monitor-test PRIVATE Qt6::Core Qt6::DBus Qt6::Test)
    target_include_directories(bluez-monitor-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_options(bluez-monitor-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME bluez-monitor-test COMMAND bluez-monitor-test)
    add_executable(lock-verification-test
        tests/lock_verification_test.cpp
        include/smartlocker/session_lock_state.hpp
    )
    set_target_properties(lock-verification-test PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_link_libraries(lock-verification-test PRIVATE smartlocker-state-machine)
    target_include_directories(lock-verification-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_options(lock-verification-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME lock-verification-test COMMAND lock-verification-test)
    add_test(NAME daemon-version COMMAND kde-bluetooth-smartlocker --version)
    add_test(NAME daemon-policy-options COMMAND kde-bluetooth-smartlocker --away-seconds 15 --minimum-present 1 --version)
    add_test(NAME daemon-zero-second-options COMMAND kde-bluetooth-smartlocker --away-seconds 0 --resume-grace-seconds 0 --version)
    add_test(NAME daemon-notification-option COMMAND kde-bluetooth-smartlocker --prelock-notify --version)
    add_test(NAME daemon-lock-command-option COMMAND kde-bluetooth-smartlocker --lock-command /usr/bin/loginctl --version)
    add_test(NAME daemon-invalid-device COMMAND kde-bluetooth-smartlocker --device invalid)
    set_tests_properties(daemon-invalid-device PROPERTIES WILL_FAIL TRUE)
    add_test(NAME daemon-duplicate-device COMMAND kde-bluetooth-smartlocker --device AA:BB:CC:DD:EE:FF
                                                        --device /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF)
    set_tests_properties(daemon-duplicate-device PROPERTIES WILL_FAIL TRUE)
    add_test(NAME daemon-minimum-present-exceeds-devices COMMAND kde-bluetooth-smartlocker --device /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF --minimum-present 2)
    set_tests_properties(daemon-minimum-present-exceeds-devices PROPERTIES WILL_FAIL TRUE)
    add_test(NAME documentation-options
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-documentation-checker.sh $<TARGET_FILE:kde-bluetooth-smartlocker>
    )
    add_executable(device-settings-fake-services tests/device_settings_fake_services.cpp)
    target_include_directories(device-settings-fake-services PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(device-settings-fake-services PRIVATE Qt6::Core Qt6::DBus)
    target_compile_options(device-settings-fake-services PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME daemon-device-settings-api
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/device_settings_dbus_test.sh $<TARGET_FILE:kde-bluetooth-smartlocker> $<TARGET_FILE:device-settings-fake-services>
    )
    set_tests_properties(daemon-device-settings-api PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    add_test(NAME daemon-config-api
        COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/config_api_dbus_test.sh $<TARGET_FILE:kde-bluetooth-smartlocker> $<TARGET_FILE:device-settings-fake-services>
    )
    set_tests_properties(daemon-config-api PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    # Drives the real daemon to the lock path with a recording lock command, so the screen can
    # never actually be locked. Verifies the absence -> countdown -> lock-session execution.
    add_test(NAME daemon-lock-path
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/lock_path_test.sh $<TARGET_FILE:kde-bluetooth-smartlocker>
    )
    set_tests_properties(daemon-lock-path PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
endif()
