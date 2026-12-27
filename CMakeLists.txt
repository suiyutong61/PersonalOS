cmake_minimum_required(VERSION 3.24)

project(POSE VERSION 0.30.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# .docx 导入用 Qt 私有 QZipReader（仅取 word/document.xml 的纯文字）；打开私有模块目标。
set(QT_FIND_PRIVATE_MODULES TRUE)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Sql Network Test)
qt_standard_project_setup(REQUIRES 6.10)

# 领域/存储最小核心：独立于 UI，可被测试直接驱动。
add_library(pose_core STATIC
    src/AppVersion.h
    src/TodayStore.h
    src/TodayStore.cpp
    src/TodayViewModel.h
    src/TodayViewModel.cpp
    src/SettingsStore.h
    src/SettingsStore.cpp
    src/SettingsViewModel.h
    src/SettingsViewModel.cpp
    src/ReviewViewModel.h
    src/ReviewViewModel.cpp
    src/CalendarStore.h
    src/CalendarStore.cpp
    src/CalendarViewModel.h
    src/CalendarViewModel.cpp
    src/ChineseCalendar.h
    src/ChineseCalendar.cpp
    src/GoalStore.h
    src/GoalStore.cpp
    src/GoalViewModel.h
    src/GoalViewModel.cpp
    src/MemoryStore.h
    src/MemoryStore.cpp
    src/MemoryViewModel.h
    src/MemoryViewModel.cpp
    src/AchievementViewModel.h
    src/AchievementViewModel.cpp
    src/TaskSummaryViewModel.h
    src/TaskSummaryViewModel.cpp
)
target_include_directories(pose_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(pose_core PUBLIC
    POSE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    POSE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
)
target_link_libraries(pose_core PUBLIC Qt6::Core Qt6::Sql Qt6::Network Qt6::Gui)
target_link_libraries(pose_core PRIVATE Qt6::CorePrivate)
if(WIN32)
    # API Key 用 DPAPI（CryptProtectData）加密落盘
    target_link_libraries(pose_core PUBLIC crypt32)
endif()

# GUI：POSE 主程序。
qt_add_executable(pose
    src/main.cpp
)

set(POSE_QML_FILES
    qml/Main.qml
    qml/Theme.qml
    qml/components/PoseButton.qml
    qml/components/TaskRow.qml
    qml/modules/SideNav.qml
    qml/modules/SideNavItem.qml
    qml/modules/PageHeader.qml
    qml/modules/TaskModule.qml
    qml/modules/ReviewModule.qml
    qml/modules/CalendarModule.qml
    qml/modules/NextImportantBanner.qml
    qml/modules/SystemClock.qml
    qml/modules/GoalModule.qml
    qml/modules/MemoryModule.qml
    qml/modules/AchievementModule.qml
    qml/modules/SettingsModule.qml
    qml/modules/settings/ModelsPage.qml
    qml/modules/settings/GeneralPage.qml
    qml/modules/settings/AboutPage.qml
    qml/modules/settings/MemoryAdminPage.qml
    qml/modules/settings/ArchivedGoalsPage.qml
    qml/modules/settings/ProviderCard.qml
    qml/modules/settings/SettingsInput.qml
)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(pose
    URI POSE
    VERSION 1.0
    QML_FILES
        ${POSE_QML_FILES}
)

set_target_properties(pose PROPERTIES
    WIN32_EXECUTABLE TRUE
)

if(WIN32)
    target_sources(pose PRIVATE assets/branding/pose.rc)
endif()
qt_add_resources(pose "pose_branding"
    PREFIX "/branding"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding"
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/pose-icon-256.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/pose-icon.svg"
)

target_link_libraries(pose PRIVATE
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Gui
    pose_core
)

# 测试
enable_testing()

qt_add_executable(tst_today
    tests/tst_today.cpp
)
target_link_libraries(tst_today PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    pose_core
)
add_test(NAME tst_today COMMAND tst_today)

qt_add_executable(tst_settings
    tests/tst_settings.cpp
)
target_link_libraries(tst_settings PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    pose_core
)
add_test(NAME tst_settings COMMAND tst_settings)

qt_add_executable(tst_review
    tests/tst_review.cpp
)
target_link_libraries(tst_review PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    pose_core
)
add_test(NAME tst_review COMMAND tst_review)

qt_add_executable(tst_calendar
    tests/tst_calendar.cpp
)
target_link_libraries(tst_calendar PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    pose_core
)
add_test(NAME tst_calendar COMMAND tst_calendar)

qt_add_executable(tst_goals
    tests/tst_goals.cpp
)
target_link_libraries(tst_goals PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    Qt6::CorePrivate
    pose_core
)
add_test(NAME tst_goals COMMAND tst_goals)

qt_add_executable(tst_achievements
    tests/tst_achievements.cpp
)
target_link_libraries(tst_achievements PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    Qt6::CorePrivate
    pose_core
)
add_test(NAME tst_achievements COMMAND tst_achievements)

qt_add_executable(tst_task_summary
    tests/tst_task_summary.cpp
)
target_link_libraries(tst_task_summary PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    Qt6::CorePrivate
    pose_core
)
add_test(NAME tst_task_summary COMMAND tst_task_summary)

qt_add_executable(tst_v14_scaffold
    tests/tst_v14_scaffold.cpp
)
target_link_libraries(tst_v14_scaffold PRIVATE
    Qt6::Test
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    Qt6::CorePrivate
    pose_core
)
target_compile_definitions(tst_v14_scaffold PRIVATE POSE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME tst_v14_scaffold COMMAND tst_v14_scaffold)

# 无界面的 QML 加载检查（需要平台插件；使用 offscreen 后端）。
add_test(NAME pose_ui_check COMMAND pose --ui-check)
set_tests_properties(pose_ui_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-check-settings.json"
)

# 设置页单独加载检查（进入「模型」页）。
add_test(NAME pose_ui_settings_check COMMAND pose --ui-check --ui-module=settings)
set_tests_properties(pose_ui_settings_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-check-settings.json"
)

# v0.22：设置 → 记忆管理 / 归档目标 页面加载检查。
add_test(NAME pose_ui_settings_memory_check COMMAND pose --ui-check --ui-module=settings --ui-section=memory)
set_tests_properties(pose_ui_settings_memory_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-settings-memory-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-settings-memory-check-settings.json"
)
add_test(NAME pose_ui_settings_archive_check COMMAND pose --ui-check --ui-module=settings --ui-section=archive)
set_tests_properties(pose_ui_settings_archive_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-settings-archive-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-settings-archive-check-settings.json"
)

# v0.22：设置 → 记忆管理 / 归档目标 界面接线回归（offscreen，副本库）。
add_test(NAME pose_ui_memory_admin_flow_check COMMAND pose --ui-check --ui-module=settings --ui-section=memory --ui-memory-admin-flow-check)
set_tests_properties(pose_ui_memory_admin_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-memory-admin-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-memory-admin-flow-check-settings.json"
)
add_test(NAME pose_ui_archive_admin_flow_check COMMAND pose --ui-check --ui-module=settings --ui-section=archive --ui-archive-admin-flow-check)
set_tests_properties(pose_ui_archive_admin_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-archive-admin-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-archive-admin-flow-check-settings.json"
)

# 目标页单独加载检查（进入「目标」模块）。
add_test(NAME pose_ui_goals_check COMMAND pose --ui-check --ui-module=goals)
set_tests_properties(pose_ui_goals_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-goals-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-goals-check-settings.json"
)

# 成就页单独加载检查（v0.21，进入「成就」模块）。
add_test(NAME pose_ui_achievements_check COMMAND pose --ui-check --ui-module=achievements)
set_tests_properties(pose_ui_achievements_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-achievements-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-achievements-check-settings.json"
)

# 成就页界面接线回归（v0.21，offscreen，只读，副本库）：三个大按钮 → 子区 → 返回。
add_test(NAME pose_ui_achievements_flow_check COMMAND pose --ui-check --ui-module=achievements --ui-achievements-flow-check)
set_tests_properties(pose_ui_achievements_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-achievements-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-achievements-flow-check-settings.json"
)

# 目标页界面接线回归（offscreen）：新建→保存→编辑→保存→自动标题→列表→打开→删除→导入→保存。
add_test(NAME pose_ui_goals_flow_check COMMAND pose --ui-check --ui-module=goals --ui-goal-flow-check)
set_tests_properties(pose_ui_goals_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-goals-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-goals-flow-check-settings.json"
)

# 任务输入框多行行为（v0.22，offscreen，副本库）：Shift+Enter 换行 → Enter 提交 → 任务行完整显示两行。
add_test(NAME pose_ui_task_flow_check COMMAND pose --ui-check --ui-module=tasks --ui-task-flow-check)
set_tests_properties(pose_ui_task_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-task-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-task-flow-check-settings.json"
)

# 日历页加载检查（v0.20）。
add_test(NAME pose_ui_calendar_check COMMAND pose --ui-check --ui-module=calendar)
set_tests_properties(pose_ui_calendar_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-calendar-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-calendar-check-settings.json"
)

# 日历「已有标记 → 修改 / 删除」界面接线回归（v0.20，offscreen，副本库）。
add_test(NAME pose_ui_calendar_flow_check COMMAND pose --ui-check --ui-module=calendar --ui-calendar-flow-check)
set_tests_properties(pose_ui_calendar_flow_check PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;POSE_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-calendar-flow-check.db;POSE_SETTINGS_PATH=${CMAKE_CURRENT_BINARY_DIR}/ui-calendar-flow-check-settings.json"
)

# ── Windows 运行库自包含：让 build/ 下的 pose.exe 与 tst_*.exe 不依赖外部 PATH 就能启动 ──
# 背景：之前 build/ 下没有 Qt/MinGW DLL，CTest 也没给测试配 PATH；换到没加 Qt PATH 的终端/工具里
# 直接跑 tst_v14_scaffold.exe 等会弹「找不到 Qt6Gui.dll」系统错误框。这里做两层保险：
# 1) 构建后把 Qt/MinGW 运行库、QML 插件和 offscreen/qwindows 平台插件放进 build/（双击/直接跑也不缺 DLL）；
# 2) 给 CTest 统一注入 PATH 前缀与 offscreen 环境，任何 shell/IDE 直接跑 ctest 都不弹窗、不抢桌面焦点。
if(WIN32)
    get_filename_component(POSE_QT_ROOT "${Qt6_DIR}/../../.." ABSOLUTE)
    set(POSE_QT_BIN_DIR "${POSE_QT_ROOT}/bin")
    get_filename_component(POSE_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(POSE_WINDEPLOYQT NAMES windeployqt HINTS "${POSE_QT_BIN_DIR}" REQUIRED)

    add_custom_target(pose_runtime_bundle
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/platforms"
        COMMAND "${POSE_WINDEPLOYQT}" --release --no-translations --no-system-d3d-compiler --compiler-runtime
                --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
                --dir "${CMAKE_CURRENT_BINARY_DIR}"
                "$<TARGET_FILE:pose>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_QT_BIN_DIR}/Qt6Test.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/Qt6Test.dll"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_QT_ROOT}/plugins/platforms/qoffscreen.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/platforms/qoffscreen.dll"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_QT_ROOT}/plugins/platforms/qminimal.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/platforms/qminimal.dll"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_MINGW_BIN_DIR}/libgcc_s_seh-1.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/libgcc_s_seh-1.dll"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_MINGW_BIN_DIR}/libstdc++-6.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/libstdc++-6.dll"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${POSE_MINGW_BIN_DIR}/libwinpthread-1.dll"
                "${CMAKE_CURRENT_BINARY_DIR}/libwinpthread-1.dll"
        DEPENDS pose
        VERBATIM
        COMMENT "Deploying Qt/MinGW runtime DLLs and offscreen platform plugin into build/"
    )
    foreach(_pose_exe_target IN ITEMS
            tst_today tst_settings tst_review tst_calendar tst_goals tst_achievements tst_task_summary tst_v14_scaffold)
        add_dependencies(${_pose_exe_target} pose_runtime_bundle)
    endforeach()

    get_property(POSE_ALL_TESTS DIRECTORY PROPERTY TESTS)
    foreach(_pose_test IN LISTS POSE_ALL_TESTS)
        set_property(TEST "${_pose_test}" APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${POSE_QT_BIN_DIR}"
            "PATH=path_list_prepend:${POSE_MINGW_BIN_DIR}"
            "QT_QPA_PLATFORM=set:offscreen"
        )
    endforeach()
endif()
