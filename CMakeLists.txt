cmake_minimum_required(VERSION 3.16)

project(qiancao VERSION 0.1 LANGUAGES C CXX)

# ==================== 全局设置 ====================
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-DNOMINMAX)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wno-attributes)
endif()


# ==================== Python 版本选择（Windows / Linux 自动切换） ====================
if(WIN32)
    set(USE_FREETHREADING_PYTHON ON)
else()
    set(USE_FREETHREADING_PYTHON OFF)
endif()

set(KEY_CONTENT "")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/key.txt")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/key.txt" KEY_CONTENT)
    string(STRIP "${KEY_CONTENT}" KEY_CONTENT)
else()
    message(WARNING "key.txt not found, using EMPTY default key!")
endif()

if(MSVC)
    string(REGEX REPLACE "/showIncludes" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REGEX REPLACE "/showIncludes" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
endif()

# ---------- Windows：使用 t 版 Python（手动配置） ----------
if(WIN32 AND USE_FREETHREADING_PYTHON)
    set(PYTHON_FT_ROOT "C:/Users/Airuan/AppData/Local/Python/pythoncore-3.14t-64"
        CACHE PATH "Path to free-threaded Python installation")

    set(Python_EXECUTABLE "${PYTHON_FT_ROOT}/python3.14t.exe" CACHE FILEPATH "Python interpreter")
    set(Python_INCLUDE_DIRS "${PYTHON_FT_ROOT}/include" CACHE PATH "Python include directories")
    set(Python_LIBRARIES "${PYTHON_FT_ROOT}/libs/python314t.lib" CACHE FILEPATH "Python library")
    set(Python_LIBRARY "${Python_LIBRARIES}" CACHE FILEPATH "Python library (alias)")

    set(Python_USE_DEBUG_LIBRARIES FALSE CACHE BOOL "Do not use debug Python libraries")
    set(Python3_USE_DEBUG_LIBRARIES FALSE CACHE BOOL "Do not use debug Python libraries")

    set(Python_Interpreter_FOUND TRUE CACHE INTERNAL "")
    set(Python_Development_FOUND TRUE CACHE INTERNAL "")
    set(Python_FOUND TRUE CACHE INTERNAL "")

    if(WIN32)
        set(PYTHON_MODULE_EXTENSION ".pyd" CACHE STRING "Python module extension")
    else()
        set(PYTHON_MODULE_EXTENSION ".so" CACHE STRING "Python module extension")
    endif()
    set(PYTHON_MODULE_PREFIX "" CACHE STRING "Python module prefix")
    set(PYTHON_IS_DEBUG "0" CACHE STRING "Python is debug build")
    set(PYBIND11_FINDPYTHON ON CACHE BOOL "Use FindPython")

    message(STATUS "Using free-threaded Python (t version) for Windows")
else()
    set(Python_EXECUTABLE "/usr/local/bin/python3.14t" CACHE FILEPATH "" FORCE)
    set(Python_INCLUDE_DIRS "/usr/local/include/python3.14t" CACHE PATH "" FORCE)
    set(Python_LIBRARIES "/usr/local/lib/libpython3.14t.so" CACHE FILEPATH "" FORCE)
    set(Python_LIBRARY "${Python_LIBRARIES}" CACHE FILEPATH "" FORCE)
    set(Python_Interpreter_FOUND TRUE CACHE INTERNAL "")
    set(Python_Development_FOUND TRUE CACHE INTERNAL "")
    set(Python_FOUND TRUE CACHE INTERNAL "")
    # 阻止 pybind11 重新查找 Python
    set(PYBIND11_FINDPYTHON OFF CACHE BOOL "" FORCE)
endif()

message(STATUS "Python Configuration:")
message(STATUS "  Executable: ${Python_EXECUTABLE}")
message(STATUS "  Include dir: ${Python_INCLUDE_DIRS}")
message(STATUS "  Library: ${Python_LIBRARIES}")
if(USE_FREETHREADING_PYTHON)
    message(STATUS "  Module extension: ${PYTHON_MODULE_EXTENSION}")
endif()

# ==================== Qt 查找（平台自动切换） ====================
if(WIN32)
    set(CMAKE_PREFIX_PATH "C:\\Aisy\\Qt\\qt-5.15.3-dynamic-msvc2019-x86_64")
    find_package(Qt5 REQUIRED COMPONENTS Widgets WebSockets Network)
else()
    set(Qt5_DIR "/usr/lib/x86_64-linux-gnu/cmake/Qt5")
    find_package(Qt5 REQUIRED COMPONENTS Widgets WebSockets Network)
endif()
find_package(OpenSSL REQUIRED) #在win使用的是 1.1.1 linux是 3.0.2
# ==================== pybind11（优先使用本地，否则从 Gitee 下载） ====================
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/pybind11/CMakeLists.txt")
    message(STATUS "Using local pybind11 from libs/pybind11")
    add_subdirectory(libs/pybind11)
else()
    include(FetchContent)
    FetchContent_Declare(
        pybind11
        GIT_REPOSITORY https://gitee.com/mirrors/pybind11.git
        GIT_TAG v3.0.4
    )
    FetchContent_MakeAvailable(pybind11)
endif()

# ==================== 项目源文件列表（全部小写，与 Windows 文件系统一致） ====================
set(RESOURCE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/resources.qrc")
if(EXISTS "${RESOURCE_FILE}")
    set(RESOURCE_SRC resources.qrc)
    message(STATUS "✅ resources.qrc found")
else()
    set(RESOURCE_SRC "")
    message(STATUS "⏭️ resources.qrc not found, skip")
endif()


set(PROJECT_SOURCES_ALL
    main.cpp
    mainwindow.cpp
    mainwindow.h
    ${RESOURCE_SRC}
    # 日志库的存储：SQLite amalgamation（单文件，Win/Linux 同一份源码，直接编进目标，
    # 不再依赖系统的 liblmdb-dev / libsqlite3-dev，打包也少一个外部库）
    libs/sqlite/sqlite3.c
    db/botdb.cpp db/botdb.h db/image-server.cpp db/kvdb.cpp db/kvdb.h db/lmdbkv.h
    db/logdb.cpp db/logdb.h db/memkv.cpp db/memkv.h
    db/subdb.cpp db/subdb.h
    core/lottery.cpp core/lottery.h
    ui/accountpage.cpp ui/accountpage.h ui/addaccountdialog.cpp ui/addaccountdialog.h
    ui/cardwidget.cpp ui/cardwidget.h ui/chatpage.cpp ui/chatpage.h
    ui/groupannouncedialog.cpp ui/groupannouncedialog.h
    ui/flowlayout.cpp ui/flowlayout.h ui/homepage.cpp ui/homepage.h
    ui/logpage.cpp ui/logpage.h ui/pluginpage.cpp ui/pluginpage.h
    ui/ruleeditdialog.cpp ui/ruleeditdialog.h
    ui/shoppricedialog.cpp ui/shoppricedialog.h

    ui/scrolltextdialog.h
    ui/multilinedelegate.h
    ui/buttoneditor.h ui/buttoneditor.cpp
    ui/botruleconfigwidget.h ui/botruleconfigwidget.cpp
    ui/textreplaceconfigwidget.h ui/textreplaceconfigwidget.cpp
    ui/set.h ui/set.cpp
    ui/themecolors.h ui/themecolors.cpp ui/themecolorwidget.h ui/themecolorwidget.cpp
    ui/keywordmatchconfigwidget.h ui/keywordmatchconfigwidget.cpp
    ui/keywordpunishconfigwidget.h ui/keywordpunishconfigwidget.cpp
    ui/blacklistpage.h ui/blacklistpage.cpp
    ui/forbiddenwordpage.h ui/forbiddenwordpage.cpp
    ui/helppage.h ui/helppage.cpp
    ui/scheduleconfigwidget.h ui/scheduleconfigwidget.cpp
    python/sharedmemorybridge.cpp python/sharedmemorybridge.h
    core/global.h core/global.cpp
    core/api.cpp
    core/qchash.h
    core/accountinfo.h core/accountinfo.cpp
    core/qqbotclient.h core/qqbotclient.cpp
    python/python_api.cpp
    core/ahocorasick.h
    core/qq_bind_login.h
    core/devlogin.h core/devlogin.cpp
    plugin/node_process.h plugin/node_process.cpp
    plugin/node_plugin_manager.h plugin/node_plugin_manager.cpp
    core/placeholderlineedit.h core/placeholderlineedit.cpp
    core/placeholdertextedit.h core/placeholdertextedit.cpp
    ui/cpphighlighter.h ui/cpphighlighter.cpp
    ui/htmltoimagewidget.h ui/htmltoimagewidget.cpp
    network/screenshotsyncclient.h network/screenshotsyncclient.cpp
    ai/aiwidget.h ai/aiwidget.cpp
    ai/aiwidget2.cpp
    ai/role.h
    ai/plts.h ai/plts.cpp ai/plts.ui
    ai/aisxw.h ai/aisxw.cpp ai/aisxw.ui
    ai/bqbgl.h ai/bqbgl.cpp ai/bqbgl.ui
    core/machinekey.h
    ai/qunguan.h ai/qunguan.cpp ai/qunguan.ui
    ui/statuschartwidget.h ui/statuschartwidget.cpp
    network/clientconnection.h network/clientconnection.cpp
    network/websocketserver.h network/websocketserver.cpp
    network/webuiadmin.h network/webuiadmin.cpp
    ai/aifujia.h ai/aifujia.cpp ai/aifujia.ui
    ui/chatwidget.h
    ui/appwindow.h ui/appwindow.cpp
    db/vectormemory.h
    python/pythonparser.h python/pythonparser.cpp
    plugin/pluginmarketwindow.h plugin/pluginmarketwindow.cpp
    network/netmanager.h network/netmanager.cpp
    plugin/pluginmarket.h
    core/cnbuploader.h
    core/cospool.h
    ui/menupanelwidget.h ui/menupanelwidget.cpp
    ui/ui_menupanelwidget.ui
    core/apiprocessor.h core/apiprocessor.cpp
    ai/nickreviewwidget.h ai/nickreviewwidget.cpp
    ui/lotterypage.h ui/lotterypage.cpp
    ui/materialwidget.h ui/materialwidget.cpp
    core/api2.cpp
    core/cnbuploader.cpp
    core/qcffmpeg.h core/qcffmpeg.cpp
    core/qrcodegen.h core/qrcodegen.cpp   # 本地二维码生成（扫码登录用，纯标准库，不联网）
)


if(NOT WIN32)
    # Linux / macOS 下不需要 Windows 独有的共享内存桥接
    list(REMOVE_ITEM PROJECT_SOURCES_ALL
        python/sharedmemorybridge.cpp
        python/sharedmemorybridge.h
    )
endif()
# ==================== 音频：进程内 ffmpeg.dll（动态加载）+ 外部 ffmpeg.exe 兜底 ====================
# 2026-10-17 起，音频链路的**首选**是自建的精简 ffmpeg.dll：
#   core/qcffmpeg.cpp 用 QLibrary **运行时**加载（不用到就不加载，缺文件也不影响进程启动），
#   缺 DLL 时会去 Gitee release 下完整包、只抽出 ffmpeg.dll 放到程序目录。
#   能力：探测时长/视频轨、转音频格式、视频提音频、按 4:58 流复制切段。
#
# 外部 ffmpeg.exe 那条路**保留**为兜底（DLL 补不下来 / Linux 没编 .so 时自动退回），
# 代码在 core/api.cpp 的 probeMediaInfo / convertAudioToSilk / splitM4aSegments 里。
#
# ⚠ libs/ffmpeg/ 只是**源码与产物目录**（qc_ffmpeg.c + build-win.sh + win-x64/bin/ffmpeg.dll），
#   **不参与**本工程的链接：主程序一行 libav 符号都没有，永远只通过 QLibrary 打交道。
# 下面这些目录**已从工程里整体移除**，不要再加回来：
#   libs/opus      —— libopus 编码（原 core/opusconvert.cpp 用）
#   libs/decoders  —— 单文件解码库 dr_mp3/dr_flac/dr_wav/stb_vorbis/minimp4（原 core/audiodecoder.cpp 用）
# 更早还删过 libs/faad2（GPL-2.0-or-later，静态链进主程序会污染许可证）。

# ==================== 构建目标 ====================
if(WIN32)
    add_executable(qiancao WIN32 ${PROJECT_SOURCES_ALL}


    )
else()
    add_executable(qiancao ${PROJECT_SOURCES_ALL})
endif()

# Windows 资源文件（仅 Windows）
if(WIN32)
    target_sources(qiancao PRIVATE app.rc)
endif()



# ==================== 链接库和包含目录（平台自动切换） ====================
if(WIN32)
    set(LMDB_LIB_PATH ${CMAKE_CURRENT_SOURCE_DIR}/libs/LMDB/lmdb.lib)
    target_link_libraries(qiancao PRIVATE
        Qt5::Widgets
        Qt5::WebSockets
        Qt5::Network
        ${LMDB_LIB_PATH}
        pybind11::module
        ${Python_LIBRARIES}
        OpenSSL::Crypto          # 对应 libcrypto
        OpenSSL::SSL             # 对应 libssl
    )
else()
    find_library(LMDB_LIB_PATH NAMES lmdb liblmdb PATHS /usr/lib/x86_64-linux-gnu /usr/lib /usr/local/lib)
    if(NOT LMDB_LIB_PATH)
        message(FATAL_ERROR "LMDB library not found. Install with: sudo apt install liblmdb-dev")
    else()
        message(STATUS "Found LMDB: ${LMDB_LIB_PATH}")
    endif()
    target_link_libraries(qiancao PRIVATE
        Qt5::Widgets
        Qt5::WebSockets
        Qt5::Network
        ${LMDB_LIB_PATH}
        pybind11::module
        ${Python_LIBRARIES}
        OpenSSL::Crypto          # 对应 libcrypto
        OpenSSL::SSL             # 对应 libssl
    )
endif()





target_include_directories(qiancao PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/db
    ${CMAKE_CURRENT_SOURCE_DIR}/core
    ${CMAKE_CURRENT_SOURCE_DIR}/plugin
    ${CMAKE_CURRENT_SOURCE_DIR}/network
    ${CMAKE_CURRENT_SOURCE_DIR}/python
    ${CMAKE_CURRENT_SOURCE_DIR}/ai
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/LMDB
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/sqlite
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/hnswlib
    ${Python_INCLUDE_DIRS}
)

if(USE_FREETHREADING_PYTHON)
    target_compile_definitions(qiancao PRIVATE Py_GIL_DISABLED=1)
endif()

# ==================== 平台特定编译选项 ====================
if(MSVC)
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG")
    # /MP：多进程并行编译。core/global.h 是公共头（直接 include 34 个头，被 49 个 .cpp 引用），
    # 动任何一个业务头都会触发这 49 个 TU 重编。串行跑一遍要几分钟，开 /MP 后按逻辑核数并行，
    # 全量重编的墙钟时间基本被核数除掉。注意它**不减少**重编的文件数，只是并行化。
    #
    # ⚠ /MP 与 /Zi 同用时，所有 cl.exe 共享同一个 .pdb，由 mspdbsrv.exe 串行写，正常没问题；
    #   万一出现 "C1041: cannot open program database"，把对应配置的 /Zi 换成 /Z7
    #   （调试信息写进 .obj，不走共享 .pdb）即可。
    # ⚠ 与 /Gm（已废弃）不兼容，本项目未使用。
    target_compile_options(qiancao PRIVATE /utf-8 /MP)
    target_compile_definitions(qiancao PRIVATE
        QT_NO_ACCESSIBILITY
        _SCL_SECURE_NO_WARNINGS
        _CRT_SECURE_NO_WARNINGS
        ENCRYPTION_KEY="${KEY_CONTENT}"
    )
elseif(UNIX)

    # 注意：Release 默认是 -O3 -DNDEBUG，再叠全量 -g 会让 cc1plus 峰值内存翻倍。
    # Linux 大 TU（pluginpage.cpp ~7k 行 / api.cpp ~6.7k 行）单个就要 2~4GB，
    # 之前 make -j8 被 OOM killer 杀掉就是这里放大的。产物最后还要 strip，
    # 所以只保留行号级调试信息，够看崩溃栈，内存省一大截。
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -g1 -fno-var-tracking")
        # 掐住 GCC 的 GC 阈值：默认值按物理内存自动放大（8G 机器上堆能涨到 1GB+ 才回收），
        # 这里压到「涨 10% 或 128MB 就回收」——单 TU 峰值内存明显下降，编译稍慢
        set(QC_LOWMEM_PARAMS --param=ggc-min-expand=10 --param=ggc-min-heapsize=131072)
    else()
        set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -g")
        set(QC_LOWMEM_PARAMS)
    endif()
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} -g")

    target_compile_definitions(qiancao PRIVATE
        QT_NO_ACCESSIBILITY
        ENCRYPTION_KEY="${KEY_CONTENT}"
    )
    target_compile_options(qiancao PRIVATE ${QC_LOWMEM_PARAMS})
endif()

# ==================== macOS / iOS 应用设置 ====================
set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.qiancao)
set_target_properties(qiancao PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS qiancao
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)