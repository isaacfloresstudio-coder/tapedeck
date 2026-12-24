cmake_minimum_required(VERSION 3.22)

# Static MSVC runtime (/MT, /MTd) so the built exe doesn't depend on the Visual C++
# Redistributable being installed on whatever machine it's shared to.
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# macOS: one universal app (Apple Silicon + Intel) that runs on macOS 11 Big Sur and later (the
# first release for Apple Silicon). Must be set before project(); ignored on Windows and Android.
# Override on the command line (e.g. -DCMAKE_OSX_ARCHITECTURES=arm64 for a quicker local build).
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS CPU slices")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS TapeDeck runs on")

project(TapeDeck VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.6
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

# macOS app bundle (Info.plist). Only Apple builds use these; Windows and Android are unchanged.
#  - Microphone: without NSMicrophoneUsageDescription macOS silently hands TapeDeck silence
#    instead of asking, so recording "works" but every take is empty.
#  - Documents: the library lives in ~/Documents/TapeDeck Library, which macOS 10.15+ guards.
#  - Local network: Wi-Fi sync with the phone (macOS 15 asks before an app talks to the LAN).
#  - .tdbook: double-clicking a book from the phone in Finder opens (imports) it in TapeDeck.
#  - Hardened runtime stays OFF: the app is ad-hoc signed (no Apple Developer ID, no notarization),
#    and only notarization requires it. With it on, the microphone would also need the
#    com.apple.security.device.audio-input entitlement passed to codesign; off, the usage text is
#    all macOS needs for a non-sandboxed app.
set(tapedeck_apple_options)
if(APPLE)
    set(tapedeck_apple_options
        BUNDLE_ID "com.isaac.tapedeck"
        MICROPHONE_PERMISSION_ENABLED TRUE
        MICROPHONE_PERMISSION_TEXT "TapeDeck records from your microphone or audio interface."
        HARDENED_RUNTIME_ENABLED FALSE
        DOCUMENT_EXTENSIONS "tdbook"
        PLIST_TO_MERGE "<plist><dict>
  <key>NSDocumentsFolderUsageDescription</key>
  <string>TapeDeck keeps your songs and recordings in Documents/TapeDeck Library.</string>
  <key>NSLocalNetworkUsageDescription</key>
  <string>TapeDeck syncs your library with TapeDeck on your phone over Wi-Fi.</string>
  <key>LSMinimumSystemVersion</key>
  <string>${CMAKE_OSX_DEPLOYMENT_TARGET}</string>
  <key>LSApplicationCategoryType</key>
  <string>public.app-category.music</string>
</dict></plist>")
endif()

juce_add_gui_app(TapeDeck
    PRODUCT_NAME "TapeDeck"
    COMPANY_NAME "Isaac"
    COMPANY_COPYRIGHT "Copyright (c) 2026 Isaac Flores"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/cassette_48.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/cassette_32.png"
    ${tapedeck_apple_options}
)

# Use the authored Windows sizes, including the simplified 16 px cover.
if(WIN32)
    get_target_property(tapedeck_generated TapeDeck JUCE_GENERATED_SOURCES_DIRECTORY)
    configure_file(Resources/icons/book.ico "${tapedeck_generated}/icon.ico" COPYONLY)
endif()

# Pixel display font (Press Start 2P, SIL OFL - see Resources/fonts/PressStart2P-OFL.txt).
juce_add_binary_data(TapeDeckBinaryData
    SOURCES
        Resources/fonts/PressStart2P-Regular.ttf
        Resources/legal/LICENSE.txt
        Resources/legal/THIRD_PARTY_NOTICES.txt
        Resources/ableton/LiveSet.xml
        Resources/ableton/AudioTrack.xml
        Resources/ableton/AudioClip.xml
        Resources/splash/splash_book.png
        Resources/splash/splash_logo.png
)

target_sources(TapeDeck
    PRIVATE
        Source/Main.cpp
        Source/MainComponent.cpp
        Source/AudioEngine.cpp
        Source/Track.cpp
        Source/TrackComponent.cpp
        Source/ClipComponent.cpp
        Source/TimelineComponent.cpp
        Source/MixerChannel.cpp
        Source/MixerChannelComponent.cpp
        Source/Project.cpp
        Source/KnobLookAndFeel.cpp
        Source/SettingsPanel.cpp
        Source/ConsoleLookAndFeel.cpp
)

target_compile_definitions(TapeDeck
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:TapeDeck,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:TapeDeck,JUCE_VERSION>"
)

# Dev only: the phone (touch) layout in a desktop build, for --ui-size + --ui-snapshot checks.
# Use its own build folder:  cmake -S . -B build/touch -DTAPEDECK_TOUCH_PREVIEW=ON
option(TAPEDECK_TOUCH_PREVIEW "Desktop build with the phone (touch) layout - for layout checks only" OFF)
if(TAPEDECK_TOUCH_PREVIEW)
    target_compile_definitions(TapeDeck PRIVATE TAPEDECK_TOUCH_PREVIEW=1)
endif()

# ASIO (Windows): needs Steinberg's ASIO SDK (dual-licensed; TapeDeck, being AGPLv3, uses its GPLv3
# option). It isn't committed here: download it from https://www.steinberg.net/developers/. Point TAPEDECK_ASIO_SDK at an unpacked SDK folder (the one
# holding common/iasiodrv.h); when it isn't there, TapeDeck builds without ASIO as before.
set(TAPEDECK_ASIO_SDK "$ENV{USERPROFILE}/sdk/asiosdk" CACHE PATH "Steinberg ASIO SDK folder (contains common/iasiodrv.h)")
if(WIN32 AND EXISTS "${TAPEDECK_ASIO_SDK}/common/iasiodrv.h")
    message(STATUS "TapeDeck: ASIO enabled (${TAPEDECK_ASIO_SDK})")
    target_compile_definitions(TapeDeck PRIVATE JUCE_ASIO=1 TAPEDECK_ASIO_LOGO=1)
    target_include_directories(TapeDeck PRIVATE "${TAPEDECK_ASIO_SDK}/common")
    # Steinberg's "ASIO compatible" logo (white, for the dark settings panel), required next to
    # any control that turns ASIO on. Taken from the SDK at build time, never committed.
    file(GLOB tapedeck_asio_logo "${TAPEDECK_ASIO_SDK}/Steinberg ASIO Logo Artwork/ASIO-compatible-logo-Steinberg-*white-transparent-RGB.png")
    configure_file("${tapedeck_asio_logo}" "${CMAKE_BINARY_DIR}/asio/asio_logo.png" COPYONLY)
    juce_add_binary_data(TapeDeckAsioData HEADER_NAME AsioData.h NAMESPACE AsioData
        SOURCES "${CMAKE_BINARY_DIR}/asio/asio_logo.png")
    target_link_libraries(TapeDeck PRIVATE TapeDeckAsioData)
else()
    message(STATUS "TapeDeck: ASIO SDK not found at ${TAPEDECK_ASIO_SDK} - building without ASIO")
endif()

target_link_libraries(TapeDeck
    PRIVATE
        TapeDeckBinaryData
        juce::juce_audio_utils
        juce::juce_audio_devices
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
