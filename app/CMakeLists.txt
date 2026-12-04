if(DEFINED ENV{QT_DIR})
    list(APPEND CMAKE_PREFIX_PATH "$ENV{QT_DIR}")
endif()
find_package(Qt6 6.5 QUIET COMPONENTS Widgets Network)
if(NOT Qt6_FOUND)
    message(WARNING "Qt6 not found: skipping the desktop app. Set QT_DIR / CMAKE_PREFIX_PATH or use -DTOB_BUILD_APP=OFF.")
    return()
endif()

qt_standard_project_setup()
# The app compiles alongside the engine, not after it: moc reads only the app's own headers, so it need not wait for
# the engine to be built (CMake's default), and the libraries below are plain add_library (qt_add_library would add
# QML type extraction, which waits for the engine too).
set(CMAKE_AUTOGEN_ORIGIN_DEPENDS OFF)

# The tabs, editors and dialogs that TorchOfBuilding and tob_craft_selftest share, in one library: each is compiled
# once per configuration, however many of the two get built.
add_library(tob_app_ui STATIC
    Editors.h
    Editors.cpp
    GearView.h
    GearView.cpp
    NewItemWizard.h
    NewItemWizard.cpp
    CraftDialog.h
    CraftDialog.cpp
    CraftUndo.h
    CraftUndo.cpp
    DpsStrip.h
    DpsStrip.cpp
    CheckColour.h
    DpsAsk.h
    DpsAsk.cpp
    LoadoutBar.h
    LoadoutBar.cpp
    CraftBoard.h
    CraftBoard.cpp
    HeroEditor.h
    HeroEditor.cpp
    HeroBoard.h
    HeroBoard.cpp
    TalentEditor.h
    TalentEditor.cpp
    PrismDialog.h
    PrismDialog.cpp
    SlateEditor.h
    SlateEditor.cpp
    Effects.h
    HoverStyle.h
    HoverStyle.cpp
    GameLog.h
    GameLog.cpp
    PactEditor.h
    PactEditor.cpp
    FollowerEditor.h
    FollowerEditor.cpp
    Searchable.h
    Searchable.cpp
    SkillBoard.h
    SkillBoard.cpp
    SkillCard.h
    SkillCard.cpp
    SkillPicker.h
    SkillPicker.cpp
    GameImages.h
    GameImages.cpp
    UpgradesPage.h
    UpgradesPage.cpp
    ShareCode.h
    ShareCode.cpp
)
target_link_libraries(tob_app_ui PUBLIC tob_engine Qt6::Widgets)

# One precompiled header per app library (2026-11-10), as the engine has: the Qt widget headers, json and the standard
# headers most files use, parsed once instead of in each file. Without it every file spent 3-4 s parsing them, and a
# parallel Release build of ~25 such files took 30+ s per file (the check's slow-compile WARN). Only headers that never
# change go here; each file still includes what it uses (the build works without this header).
set(TOB_APP_PCH
    <QApplication> <QCheckBox> <QComboBox> <QDialog> <QFrame> <QHBoxLayout> <QLabel> <QLineEdit> <QMouseEvent>
    <QPainter> <QPainterPath> <QPixmap> <QPushButton> <QRegularExpression> <QScrollArea> <QSpinBox> <QTimer>
    <QToolButton> <QVBoxLayout> <QWidget>
    <nlohmann/json.hpp>
    <algorithm> <cmath> <functional> <map> <set> <vector>)
target_precompile_headers(tob_app_ui PRIVATE ${TOB_APP_PCH})

# The app's own code (main() and its window), as objects that both TorchOfBuilding.exe and tob_app_linkcheck.exe link:
# tools\check.ps1 -Full builds the Release app through the second, so it never replaces TorchOfBuilding.exe (the owner
# may have it open, and the link would fail).
add_library(tob_app_main OBJECT
    main.cpp
    MainWindow.h
    MainWindow.cpp
    ConfigCatalog.h
    ConfigCatalog.cpp
    ConfigPage.h
    ConfigPage.cpp
    DefenceGlance.h
    DefenceGlance.cpp
    DummyPage.h
    DummyPage.cpp
    Feedback.h
    Feedback.cpp
    MainWindowFeedback.cpp
    BuildLinks.h
    BuildLinks.cpp
    LinkHandler.h
    LinkHandler.cpp
    MainWindowLinks.cpp
    FeedbackCheck.h
    FeedbackCheck.cpp
    Updater.h
    Updater.cpp
    MainWindowUpdate.cpp
    UpdaterCheck.cpp
)
target_link_libraries(tob_app_main PUBLIC tob_app_ui Qt6::Network)
target_precompile_headers(tob_app_main PRIVATE ${TOB_APP_PCH})
if(WIN32)
    target_link_libraries(tob_app_main PUBLIC dwmapi)   # dark title bars
endif()
# Shown in the window title, so testers' screenshots say which build they used.
target_compile_definitions(tob_app_main PRIVATE TOB_VERSION="${PROJECT_VERSION}-alpha")
# The feedback Worker's address (worker/README.md): bug reports and opted-in build uploads. An empty one
# (-DTOB_FEEDBACK_URL=) hides those features; the environment variable TOB_FEEDBACK_URL overrides it at run time.
set(TOB_FEEDBACK_URL "https://tob-feedback.torchofbuilding.workers.dev" CACHE STRING "Address of the feedback Worker")
target_compile_definitions(tob_app_main PRIVATE TOB_FEEDBACK_URL="${TOB_FEEDBACK_URL}")
# TLI Companion's short build links (app/BuildLinks.h): Import share code or link, and Share as link. Empty hides
# both; the environment variable TOB_BUILDLINK_URL overrides it at run time (the window check's stand-in server).
set(TOB_BUILDLINK_URL "https://tlicompanion.com" CACHE STRING "Address of TLI Companion's build link API")
target_compile_definitions(tob_app_main PRIVATE TOB_BUILDLINK_URL="${TOB_BUILDLINK_URL}")
# The community Discord's invite link (docs/discord-setup.md): Help -> Join the Discord. Empty hides it.
set(TOB_DISCORD_URL "https://discord.gg/t8htdDwbqK" CACHE STRING "Invite link of the TorchOfBuilding Discord server")
target_compile_definitions(tob_app_main PRIVATE TOB_DISCORD_URL="${TOB_DISCORD_URL}")

qt_add_executable(TorchOfBuilding)
target_link_libraries(TorchOfBuilding PRIVATE tob_app_main)
set_target_properties(TorchOfBuilding PROPERTIES WIN32_EXECUTABLE ON)
# App icon (source: icon/TorchOfBuilding.svg): the exe's icon on Windows, and every window's.
if(WIN32)
    target_sources(TorchOfBuilding PRIVATE TorchOfBuilding.rc)
endif()
qt_add_resources(TorchOfBuilding app_icon PREFIX "/" FILES
    icon/TorchOfBuilding_16.png icon/TorchOfBuilding_24.png icon/TorchOfBuilding_32.png icon/TorchOfBuilding_48.png
    icon/TorchOfBuilding_64.png icon/TorchOfBuilding_128.png icon/TorchOfBuilding_256.png)

# The same code linked to another file, only for the checks (not shipped, not built unless asked for).
add_executable(tob_app_linkcheck EXCLUDE_FROM_ALL)
target_link_libraries(tob_app_linkcheck PRIVATE tob_app_main)
set_target_properties(tob_app_linkcheck PROPERTIES WIN32_EXECUTABLE ON)

# Headless crafter check (not shipped): QT_QPA_PLATFORM=offscreen tob_craft_selftest <data dir>
qt_add_executable(tob_craft_selftest craft_selftest.cpp)
target_link_libraries(tob_craft_selftest PRIVATE tob_app_ui)
