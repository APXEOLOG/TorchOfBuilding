if(DEFINED ENV{QT_DIR})
    list(APPEND CMAKE_PREFIX_PATH "$ENV{QT_DIR}")
endif()
find_package(Qt6 6.5 QUIET COMPONENTS Widgets)
if(NOT Qt6_FOUND)
    message(WARNING "Qt6 not found: skipping the desktop app. Set QT_DIR / CMAKE_PREFIX_PATH or use -DTOB_BUILD_APP=OFF.")
    return()
endif()

qt_standard_project_setup()

qt_add_executable(TorchOfBuilding
    main.cpp
    MainWindow.h
    MainWindow.cpp
    Editors.h
    Editors.cpp
    GearView.h
    GearView.cpp
    NewItemWizard.h
    NewItemWizard.cpp
    CraftDialog.h
    CraftDialog.cpp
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
    DefenceGlance.h
    DefenceGlance.cpp
)
target_link_libraries(TorchOfBuilding PRIVATE tob_engine Qt6::Widgets)
if(WIN32)
    target_link_libraries(TorchOfBuilding PRIVATE dwmapi)   # dark title bars
endif()
set_target_properties(TorchOfBuilding PROPERTIES WIN32_EXECUTABLE ON)
# App icon (source: icon/TorchOfBuilding.svg): the exe's icon on Windows, and every window's.
if(WIN32)
    target_sources(TorchOfBuilding PRIVATE TorchOfBuilding.rc)
endif()
qt_add_resources(TorchOfBuilding app_icon PREFIX "/" FILES
    icon/TorchOfBuilding_16.png icon/TorchOfBuilding_24.png icon/TorchOfBuilding_32.png icon/TorchOfBuilding_48.png
    icon/TorchOfBuilding_64.png icon/TorchOfBuilding_128.png icon/TorchOfBuilding_256.png)
# Shown in the window title, so testers' screenshots say which build they used.
target_compile_definitions(TorchOfBuilding PRIVATE TOB_VERSION="${PROJECT_VERSION}-alpha")

# Headless crafter check (not shipped): QT_QPA_PLATFORM=offscreen tob_craft_selftest <data dir>
qt_add_executable(tob_craft_selftest craft_selftest.cpp CraftDialog.h CraftDialog.cpp CraftBoard.h CraftBoard.cpp Editors.h Editors.cpp GearView.h GearView.cpp NewItemWizard.h NewItemWizard.cpp HeroEditor.h HeroEditor.cpp HeroBoard.h HeroBoard.cpp TalentEditor.h TalentEditor.cpp PrismDialog.h PrismDialog.cpp SlateEditor.h SlateEditor.cpp PactEditor.h PactEditor.cpp FollowerEditor.h FollowerEditor.cpp Searchable.h Searchable.cpp SkillBoard.h SkillBoard.cpp SkillCard.h SkillCard.cpp SkillPicker.h SkillPicker.cpp GameImages.h GameImages.cpp Effects.h HoverStyle.h HoverStyle.cpp UpgradesPage.h UpgradesPage.cpp ShareCode.h ShareCode.cpp GameLog.h GameLog.cpp)
target_link_libraries(tob_craft_selftest PRIVATE tob_engine Qt6::Widgets)
