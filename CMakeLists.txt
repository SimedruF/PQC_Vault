cmake_minimum_required(VERSION 3.16)
project(PQCWallet)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(PQCWALLET_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(PQCWALLET_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(PQCWALLET_BUILD_FUZZERS "Build libFuzzer security targets" OFF)

# The static libraries of vcpkg need the static C++ runtime in this program too.
if(MSVC AND VCPKG_TARGET_TRIPLET MATCHES "-static$")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(PQCWALLET_ENABLE_ASAN OR PQCWALLET_ENABLE_UBSAN)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "ASan/UBSan require GCC or Clang in this project")
    endif()

    set(PQCWALLET_SANITIZER_FLAGS)
    if(PQCWALLET_ENABLE_ASAN)
        list(APPEND PQCWALLET_SANITIZER_FLAGS -fsanitize=address)
    endif()
    if(PQCWALLET_ENABLE_UBSAN)
        list(APPEND PQCWALLET_SANITIZER_FLAGS -fsanitize=undefined)
    endif()
    add_compile_options(${PQCWALLET_SANITIZER_FLAGS} -fno-omit-frame-pointer)
    add_link_options(${PQCWALLET_SANITIZER_FLAGS})
endif()

# Find packages
find_package(OpenGL REQUIRED)
find_package(glfw3 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

# Optional: lock the vault together with the screen and before a suspend.
if(UNIX AND NOT APPLE)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(DBUS IMPORTED_TARGET dbus-1)
    endif()
    if(NOT DBUS_FOUND)
        message(WARNING "libdbus-1 not found: the vault will not lock with the screen. "
                        "Install libdbus-1-dev and configure again.")
    endif()
endif()

# Find liboqs - try different methods for cross-platform compatibility
if(WIN32)
    # Windows-specific paths
    find_path(OQS_INCLUDE_DIR oqs/oqs.h PATHS 
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/liboqs/install/include
        ${LIBOQS_ROOT}/include
        $ENV{LIBOQS_ROOT}/include
        $ENV{VCPKG_ROOT}/installed/x64-windows/include
        /usr/local/include
    )
    find_library(OQS_LIBRARY 
        NAMES oqs liboqs
        PATHS 
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/liboqs/install/lib
        ${LIBOQS_ROOT}/lib
        $ENV{LIBOQS_ROOT}/lib
        $ENV{VCPKG_ROOT}/installed/x64-windows/lib
        /usr/local/lib
    )
else()
    # Unix/Linux paths
    # HINTS: prefer the project copy over one installed under /usr/local.
    find_path(OQS_INCLUDE_DIR oqs/oqs.h
        HINTS ${CMAKE_CURRENT_SOURCE_DIR}/liboqs/build/include
        PATHS
        /usr/local/include
        /usr/include
    )
    find_library(OQS_LIBRARY oqs
        HINTS ${CMAKE_CURRENT_SOURCE_DIR}/liboqs/build/lib
        PATHS
        /usr/local/lib
        /usr/lib
    )
endif()

if(OQS_INCLUDE_DIR AND OQS_LIBRARY)
    set(OQS_FOUND TRUE)
    set(OQS_INCLUDE_DIRS ${OQS_INCLUDE_DIR})
    set(OQS_LIBRARIES ${OQS_LIBRARY})
    message(STATUS "Found liboqs: ${OQS_LIBRARY}")
    message(STATUS "liboqs include dir: ${OQS_INCLUDE_DIR}")
else()
    message(FATAL_ERROR "liboqs not found. Please install it or build from source.
    
Windows users: 
  - Try running setup_dependencies_windows.bat or build_liboqs_windows.bat
  - Or install via vcpkg: vcpkg install liboqs:x64-windows

Linux users:
  - Install via package manager or build from source
  - Make sure liboqs is installed in a standard location")
endif()

# zstd compresses the files of an archive. vcpkg and recent packages ship a CMake
# configuration; elsewhere the header and the library are enough.
find_package(zstd CONFIG QUIET)
if(TARGET zstd::libzstd_static AND NOT TARGET zstd::libzstd_shared)
    set(ZSTD_TARGET zstd::libzstd_static)
elseif(TARGET zstd::libzstd_shared)
    set(ZSTD_TARGET zstd::libzstd_shared)
else()
    find_path(ZSTD_INCLUDE_DIR zstd.h)
    find_library(ZSTD_LIBRARY NAMES zstd zstd_static)
    if(NOT ZSTD_INCLUDE_DIR OR NOT ZSTD_LIBRARY)
        message(FATAL_ERROR "zstd not found. On Debian or Ubuntu install libzstd-dev; "
                            "with vcpkg install zstd.")
    endif()
    add_library(pqcwallet_zstd UNKNOWN IMPORTED)
    set_target_properties(pqcwallet_zstd PROPERTIES
        IMPORTED_LOCATION "${ZSTD_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ZSTD_INCLUDE_DIR}")
    set(ZSTD_TARGET pqcwallet_zstd)
endif()

# Dear ImGui files
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)

# ImGuiFileDialog files
set(IMGUI_FILE_DIALOG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ImGuiFileDialog)
set(IMGUI_FILE_DIALOG_SOURCES
    ${IMGUI_FILE_DIALOG_DIR}/ImGuiFileDialog.cpp
)

# Website address parsing. ada needs C++20; its API stays inside WebOrigin.cpp.
add_library(weborigin STATIC src/WebOrigin.cpp third_party/ada/ada.cpp)
set_target_properties(weborigin PROPERTIES CXX_STANDARD 20)
target_include_directories(weborigin PUBLIC src)
target_include_directories(weborigin SYSTEM PRIVATE third_party/ada)
if(MSVC)
    target_compile_options(weborigin PRIVATE /W3 /utf-8)
endif()

# Contents of an archive. zstd stays inside ArchiveContent.cpp.
add_library(archivecontent STATIC src/ArchiveContent.cpp src/PathSecurity.cpp)
target_include_directories(archivecontent PUBLIC src)
target_link_libraries(archivecontent PUBLIC OpenSSL::Crypto Threads::Threads PRIVATE ${ZSTD_TARGET})
if(NOT MSVC)
    target_compile_options(archivecontent PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(archivecontent PRIVATE /W3 /utf-8)
endif()

add_library(systemlock STATIC src/AutoLock.cpp src/SystemLockMonitor.cpp)
target_include_directories(systemlock PUBLIC src)
if(DBUS_FOUND)
    target_compile_definitions(systemlock PRIVATE PQCWALLET_HAVE_DBUS)
    target_link_libraries(systemlock PRIVATE PkgConfig::DBUS)
endif()
if(NOT MSVC)
    target_compile_options(systemlock PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(systemlock PRIVATE /W3 /utf-8)
endif()

# Messages from the browser. The JSON library stays inside BrowserProtocol.cpp.
add_library(browserprotocol STATIC src/BrowserProtocol.cpp)
target_include_directories(browserprotocol PUBLIC src)
target_include_directories(browserprotocol SYSTEM PRIVATE third_party)
target_link_libraries(browserprotocol PUBLIC OpenSSL::Crypto)
if(NOT MSVC)
    target_compile_options(browserprotocol PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(browserprotocol PRIVATE /W3 /utf-8)
endif()

# Each file holds the code of one system and is empty on the others.
set(BROWSER_SERVER_SOURCES
    src/BrowserServer.cpp
    src/BrowserServerLinux.cpp
    src/BrowserServerWindows.cpp
)
set(BROWSER_SOURCES
    src/BrowserLog.cpp
    ${BROWSER_SERVER_SOURCES}
    src/BrowserService.cpp
    src/PasswordGenerator.cpp
)

# Source files
set(SOURCES
    src/main.cpp
    src/FileDropQueue.cpp
    src/AtomicFile.cpp
    src/PathSecurity.cpp
    src/TransactionalFileBatch.cpp
    src/LoginWindow.cpp
    src/WalletWindow.cpp
    src/PasswordManager.cpp
    src/FirstTimeSetupWindow.cpp
    src/CryptoArchive.cpp
    src/ArchiveWindow.cpp
    src/FontManager.cpp
    src/Settings.cpp
    src/EncryptedDatabase.cpp
    src/FormatValidation.cpp
    src/DatabaseManagerWindow.cpp
    src/CsvImport.cpp
    src/CsvImportDialog.cpp
    src/CardsDialog.cpp
    src/InstanceLock.cpp
    src/SecureAlloc.cpp
    src/UiPrivacy.cpp
    src/BrowserIntegration.cpp
    ${BROWSER_SOURCES}
    ${IMGUI_SOURCES}
    ${IMGUI_FILE_DIALOG_SOURCES}
)

# Create executable
add_executable(${PROJECT_NAME} ${SOURCES})


# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${IMGUI_FILE_DIALOG_DIR}
    ${OQS_INCLUDE_DIRS}
    src
)

# Link libraries
target_link_libraries(${PROJECT_NAME} 
    weborigin
    archivecontent
    systemlock
    browserprotocol
    Threads::Threads
    OpenGL::GL
    glfw
    ${OQS_LIBRARIES}
    OpenSSL::SSL
    OpenSSL::Crypto
)

# Platform-specific libraries and settings
if(WIN32)
    # Windows-specific libraries
    target_link_libraries(${PROJECT_NAME} 
        ws2_32
        crypt32
        advapi32
    )
    
    # Set Windows-specific properties
    set_target_properties(${PROJECT_NAME} PROPERTIES
        WIN32_EXECUTABLE TRUE
    )
    if(MSVC)
        # No console, but the program still starts in main(), as on other systems.
        target_link_options(${PROJECT_NAME} PRIVATE /ENTRY:mainCRTStartup)
    endif()
    
    # Copy OpenSSL DLLs to output directory if using vcpkg
    if(VCPKG_TARGET_TRIPLET)
        find_file(OPENSSL_CRYPTO_DLL 
            NAMES libcrypto-3-x64.dll libcrypto-1_1-x64.dll
            PATHS $ENV{VCPKG_ROOT}/installed/x64-windows/bin
        )
        find_file(OPENSSL_SSL_DLL 
            NAMES libssl-3-x64.dll libssl-1_1-x64.dll
            PATHS $ENV{VCPKG_ROOT}/installed/x64-windows/bin
        )
        
        if(OPENSSL_CRYPTO_DLL AND OPENSSL_SSL_DLL)
            add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${OPENSSL_CRYPTO_DLL}
                    ${OPENSSL_SSL_DLL}
                    $<TARGET_FILE_DIR:${PROJECT_NAME}>
            )
        endif()
    endif()
endif()

# Started by the browser. It has no access to the vault and links no other libraries;
# static linking lets it run where the system libraries differ, such as in a snap.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
    add_executable(pqcwallet-bridge
        src/BridgeMain.cpp
        src/BridgeLinux.cpp
        src/BridgeWindows.cpp
    )
    if(MSVC)
        target_compile_options(pqcwallet-bridge PRIVATE /W3 /utf-8)
    else()
        target_compile_options(pqcwallet-bridge PRIVATE -Wall -Wextra)
    endif()
    if(WIN32)
        target_link_libraries(pqcwallet-bridge PRIVATE advapi32)
    elseif(NOT PQCWALLET_ENABLE_ASAN AND NOT PQCWALLET_ENABLE_UBSAN)
        target_link_options(pqcwallet-bridge PRIVATE -static)
    endif()
endif()

# Compiler flags
if(NOT MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra)
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W3)
    # Enable UTF-8 support
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

include(CTest)

if(BUILD_TESTING)
    add_executable(crypto_archive_security_test
        test_files/crypto_archive_security_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/CryptoArchive.cpp
    )

    target_include_directories(crypto_archive_security_test PRIVATE src)
    target_link_libraries(crypto_archive_security_test PRIVATE archivecontent OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(crypto_archive_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(crypto_archive_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME crypto_archive_security COMMAND crypto_archive_security_test)

    add_executable(encrypted_database_security_test
        test_files/encrypted_database_security_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/EncryptedDatabase.cpp
    )

    target_include_directories(encrypted_database_security_test PRIVATE src)
    target_link_libraries(encrypted_database_security_test PRIVATE weborigin OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(encrypted_database_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(encrypted_database_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME encrypted_database_security COMMAND encrypted_database_security_test)

    add_executable(password_manager_gcm_test
        test_files/password_manager_gcm_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/TransactionalFileBatch.cpp
        src/PasswordManager.cpp
        src/CryptoArchive.cpp
        src/EncryptedDatabase.cpp
    )

    target_include_directories(password_manager_gcm_test PRIVATE src ${OQS_INCLUDE_DIRS})
    target_link_libraries(password_manager_gcm_test PRIVATE archivecontent weborigin ${OQS_LIBRARIES} OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(password_manager_gcm_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(password_manager_gcm_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME password_manager_gcm COMMAND password_manager_gcm_test)

    add_executable(secure_memory_test
        test_files/secure_memory_test.cpp
    )

    target_include_directories(secure_memory_test PRIVATE src)
    target_link_libraries(secure_memory_test PRIVATE OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(secure_memory_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(secure_memory_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME secure_memory COMMAND secure_memory_test)

    add_executable(atomic_file_integrity_test
        test_files/atomic_file_integrity_test.cpp
        src/AtomicFile.cpp
    )

    target_include_directories(atomic_file_integrity_test PRIVATE src)

    if(NOT MSVC)
        target_compile_options(atomic_file_integrity_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(atomic_file_integrity_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME atomic_file_integrity COMMAND atomic_file_integrity_test)

    add_executable(master_password_transaction_test
        test_files/master_password_transaction_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/TransactionalFileBatch.cpp
        src/PasswordManager.cpp
        src/CryptoArchive.cpp
        src/EncryptedDatabase.cpp
    )

    target_include_directories(master_password_transaction_test PRIVATE src ${OQS_INCLUDE_DIRS})
    target_link_libraries(master_password_transaction_test PRIVATE archivecontent
        weborigin
        ${OQS_LIBRARIES}
        OpenSSL::Crypto
    )

    if(NOT MSVC)
        target_compile_options(master_password_transaction_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(master_password_transaction_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME master_password_transaction COMMAND master_password_transaction_test)

    add_executable(database_backup_security_test
        test_files/database_backup_security_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/EncryptedDatabase.cpp
    )

    target_include_directories(database_backup_security_test PRIVATE src)
    target_link_libraries(database_backup_security_test PRIVATE weborigin OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(database_backup_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(database_backup_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME database_backup_security COMMAND database_backup_security_test)

    add_executable(path_validation_security_test
        test_files/path_validation_security_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/CryptoArchive.cpp
    )

    target_include_directories(path_validation_security_test PRIVATE src)
    target_link_libraries(path_validation_security_test PRIVATE archivecontent OpenSSL::Crypto)

    if(NOT MSVC)
        target_compile_options(path_validation_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(path_validation_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME path_validation_security COMMAND path_validation_security_test)

    add_executable(archive_transaction_test
        test_files/archive_transaction_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/CryptoArchive.cpp
    )

    target_include_directories(archive_transaction_test PRIVATE src)
    target_link_libraries(archive_transaction_test PRIVATE archivecontent OpenSSL::Crypto Threads::Threads)

    if(NOT MSVC)
        target_compile_options(archive_transaction_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(archive_transaction_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME archive_transaction COMMAND archive_transaction_test)

    add_executable(format_validation_security_test
        test_files/format_validation_security_test.cpp
        src/FormatValidation.cpp
    )
    target_include_directories(format_validation_security_test PRIVATE src)

    if(NOT MSVC)
        target_compile_options(format_validation_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(format_validation_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME format_validation_security COMMAND format_validation_security_test)

    add_executable(archive_boundary_security_test
        test_files/archive_boundary_security_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/CryptoArchive.cpp
    )
    target_include_directories(archive_boundary_security_test PRIVATE src)
    target_link_libraries(archive_boundary_security_test PRIVATE archivecontent OpenSSL::Crypto Threads::Threads)

    if(NOT MSVC)
        target_compile_options(archive_boundary_security_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(archive_boundary_security_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME archive_boundary_security COMMAND archive_boundary_security_test)

    add_executable(archive_compression_test
        test_files/archive_compression_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/PathSecurity.cpp
        src/CryptoArchive.cpp
    )
    target_include_directories(archive_compression_test PRIVATE src)
    target_link_libraries(archive_compression_test PRIVATE archivecontent OpenSSL::Crypto Threads::Threads)

    if(NOT MSVC)
        target_compile_options(archive_compression_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(archive_compression_test PRIVATE /W3 /utf-8)
    endif()

    add_test(NAME archive_compression COMMAND archive_compression_test)

    add_executable(session_lock_test
        test_files/session_lock_test.cpp
        src/AtomicFile.cpp
        src/FormatValidation.cpp
        src/EncryptedDatabase.cpp
        src/InstanceLock.cpp
        src/SecureAlloc.cpp
    )
    target_link_libraries(session_lock_test PRIVATE systemlock weborigin OpenSSL::Crypto)
    if(NOT MSVC)
        target_compile_options(session_lock_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(session_lock_test PRIVATE /W3 /utf-8)
    endif()
    add_test(NAME session_lock COMMAND session_lock_test)

    add_executable(csv_import_test
        test_files/csv_import_test.cpp
        src/AtomicFile.cpp
        src/CsvImport.cpp
        src/EncryptedDatabase.cpp
        src/FormatValidation.cpp
    )
    target_include_directories(csv_import_test PRIVATE src)
    target_link_libraries(csv_import_test PRIVATE weborigin OpenSSL::Crypto)
    if(NOT MSVC)
        target_compile_options(csv_import_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(csv_import_test PRIVATE /W3 /utf-8)
    endif()
    add_test(NAME csv_import COMMAND csv_import_test)

    add_executable(browser_service_test
        test_files/browser_service_test.cpp
        src/AtomicFile.cpp
        src/EncryptedDatabase.cpp
        src/FormatValidation.cpp
        src/InstanceLock.cpp
        ${BROWSER_SOURCES}
    )
    target_link_libraries(browser_service_test PRIVATE
        browserprotocol weborigin OpenSSL::Crypto Threads::Threads)
    if(NOT MSVC)
        target_compile_options(browser_service_test PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(browser_service_test PRIVATE /W3 /utf-8)
    endif()
    add_test(NAME browser_service COMMAND browser_service_test)

    if(WIN32)
        add_executable(browser_pipe_test
            test_files/browser_pipe_test.cpp
            ${BROWSER_SERVER_SOURCES}
        )
        target_link_libraries(browser_pipe_test PRIVATE browserprotocol Threads::Threads advapi32)
        if(MSVC)
            target_compile_options(browser_pipe_test PRIVATE /W3 /utf-8)
        else()
            target_compile_options(browser_pipe_test PRIVATE -Wall -Wextra)
        endif()
        add_dependencies(browser_pipe_test pqcwallet-bridge)
        # It looks for pqcwallet-bridge.exe in its own directory.
        add_test(NAME browser_pipe COMMAND browser_pipe_test)
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(browser_server_test
            test_files/browser_server_test.cpp
            ${BROWSER_SERVER_SOURCES}
            src/InstanceLock.cpp
        )
        target_link_libraries(browser_server_test PRIVATE browserprotocol Threads::Threads)
        target_compile_options(browser_server_test PRIVATE -Wall -Wextra)
        add_test(NAME browser_server COMMAND browser_server_test)

        add_executable(browser_bridge_test
            test_files/browser_bridge_test.cpp
            ${BROWSER_SERVER_SOURCES}
            src/InstanceLock.cpp
        )
        target_link_libraries(browser_bridge_test PRIVATE browserprotocol Threads::Threads)
        target_compile_options(browser_bridge_test PRIVATE -Wall -Wextra)
        add_test(NAME browser_bridge
                 COMMAND browser_bridge_test $<TARGET_FILE:pqcwallet-bridge>)
        add_test(NAME browser_bridge_install
                 COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/test_files/browser_bridge_install_test.sh
                         $<TARGET_FILE:pqcwallet-bridge>)

        add_test(NAME install
                 COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/test_files/install_test.sh)

        # The extension in a real browser, with a temporary profile and synthetic data.
        find_program(NODE_EXECUTABLE node)
        if(NODE_EXECUTABLE)
            add_test(NAME browser_extension
                     COMMAND ${NODE_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/test_files/browser_extension_test.js)
            set_tests_properties(browser_extension PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 240)
            add_test(NAME browser_extension_firefox
                     COMMAND ${NODE_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/test_files/browser_extension_firefox_test.js)
            set_tests_properties(browser_extension_firefox PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 150)
            add_test(NAME browser_extension_policy
                     COMMAND ${NODE_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/test_files/browser_extension_policy_test.js)
        endif()
    endif()

    # Simulated desktop signals on a private bus, never on the user's own.
    find_program(DBUS_RUN_SESSION dbus-run-session)
    if(DBUS_FOUND AND DBUS_RUN_SESSION)
        add_executable(system_lock_monitor_test test_files/system_lock_monitor_test.cpp)
        target_link_libraries(system_lock_monitor_test PRIVATE systemlock PkgConfig::DBUS)
        target_compile_options(system_lock_monitor_test PRIVATE -Wall -Wextra)
        add_test(NAME system_lock_monitor
                 COMMAND ${DBUS_RUN_SESSION} -- $<TARGET_FILE:system_lock_monitor_test>)
    endif()
endif()

if(PQCWALLET_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "The fuzzing target requires Clang/libFuzzer")
    endif()

    add_executable(format_parser_fuzz
        fuzz/format_parser_fuzz.cpp
        src/FormatValidation.cpp
        src/WebOrigin.cpp
        third_party/ada/ada.cpp
    )
    set_target_properties(format_parser_fuzz PROPERTIES CXX_STANDARD 20)
    target_include_directories(format_parser_fuzz PRIVATE src)
    target_include_directories(format_parser_fuzz SYSTEM PRIVATE third_party/ada)
    target_compile_options(format_parser_fuzz PRIVATE
        -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(format_parser_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)

    add_executable(archive_content_fuzz
        fuzz/archive_content_fuzz.cpp
        src/ArchiveContent.cpp
        src/PathSecurity.cpp
    )
    target_include_directories(archive_content_fuzz PRIVATE src)
    target_link_libraries(archive_content_fuzz PRIVATE OpenSSL::Crypto ${ZSTD_TARGET})
    target_compile_options(archive_content_fuzz PRIVATE
        -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(archive_content_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)

    add_executable(browser_protocol_fuzz
        fuzz/browser_protocol_fuzz.cpp
        src/BrowserProtocol.cpp
    )
    target_include_directories(browser_protocol_fuzz PRIVATE src)
    target_include_directories(browser_protocol_fuzz SYSTEM PRIVATE third_party)
    target_link_libraries(browser_protocol_fuzz PRIVATE OpenSSL::Crypto)
    target_compile_options(browser_protocol_fuzz PRIVATE
        -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(browser_protocol_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)

    add_executable(csv_import_fuzz
        fuzz/csv_import_fuzz.cpp
        src/AtomicFile.cpp
        src/CsvImport.cpp
        src/EncryptedDatabase.cpp
        src/FormatValidation.cpp
        src/WebOrigin.cpp
        third_party/ada/ada.cpp
    )
    set_target_properties(csv_import_fuzz PROPERTIES CXX_STANDARD 20)
    target_include_directories(csv_import_fuzz PRIVATE src)
    target_include_directories(csv_import_fuzz SYSTEM PRIVATE third_party third_party/ada)
    target_link_libraries(csv_import_fuzz PRIVATE OpenSSL::Crypto)
    target_compile_options(csv_import_fuzz PRIVATE
        -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(csv_import_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
