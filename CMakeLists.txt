cmake_minimum_required(VERSION 3.16)

# ── Where the version comes from ─────────────────────────────────────────────
# Git tags, not this file. Three sources, in order:
#
#   1. -DNESTDRIVE_VERSION=X.Y.Z, which is what the release workflow passes after
#      scripts/next-version.sh has worked it out from the Conventional Commits since
#      the last release. The build has to be told, because the tag for the version
#      being built does not exist yet — it is created once publishing succeeds.
#   2. The newest `v*` tag reachable from HEAD, so any ordinary clone — including one
#      opened in Qt Creator — reports the release it is descended from.
#   3. The fallback below, for a source download with no .git directory.
#
# Deliberately NOT a number maintained by hand. A version in a tracked file has to be
# edited, committed, and then merged into every other branch to stop them disagreeing;
# a tag belongs to a commit rather than a branch, so every branch that contains the
# commit already agrees. That removes the merge-back entirely rather than automating it.
#
# Read by scripts/next-version.sh when no tag exists yet, which is the only time it
# matters. It is a floor, not a statement about what is released.
set(NESTDRIVE_FALLBACK_VERSION "0.6.0")

if(NOT DEFINED NESTDRIVE_VERSION)
    find_package(Git QUIET)

    if(GIT_FOUND)
        # --abbrev=0 for the bare tag rather than a describe string: project() wants
        # X.Y.Z and would reject "v0.6.0-12-gabc1234".
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --abbrev=0 --match "v[0-9]*"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE NESTDRIVE_GIT_TAG
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
    endif()

    if(NESTDRIVE_GIT_TAG MATCHES "^v([0-9]+\\.[0-9]+\\.[0-9]+)$")
        set(NESTDRIVE_VERSION "${CMAKE_MATCH_1}")
    else()
        set(NESTDRIVE_VERSION "${NESTDRIVE_FALLBACK_VERSION}")
    endif()
endif()

project(MyNAS VERSION "${NESTDRIVE_VERSION}" LANGUAGES CXX)

# ── Which build this is, when the version cannot say ─────────────────────────
# Empty for a release, and that is the normal value. Set by the release workflow to
# something like "rc.3+b99f351" or "test-pr42+b99f351".
#
# It exists because project(VERSION ...) above accepts only MAJOR.MINOR.PATCH, so a
# pre-release cannot put "-rc.3" in the version number — configure would fail. Three
# release candidates of 0.9.0 would therefore all report themselves as 0.9.0, and a
# tester who found a problem in one of them would have no way to say which.
#
# Logged at startup beside the TLS backend, where core::Logger now records it to a
# file somebody can actually read.
set(NESTDRIVE_BUILD_ID "" CACHE STRING
    "Identifies a pre-release or test build, e.g. rc.3+b99f351. Empty for a release.")

if(NESTDRIVE_BUILD_ID)
    message(STATUS "MyNAS version ${PROJECT_VERSION} (build ${NESTDRIVE_BUILD_ID})")
else()
    message(STATUS "MyNAS version ${PROJECT_VERSION}")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── Windows header hygiene ───────────────────────────────────────────────────
# windows.h defines min and max as macros, which then collide with std::min,
# std::max and std::numeric_limits<T>::max(). The failure is confusing because
# MSVC reports a syntax error on the line using the standard facility rather than
# on the include that caused it. Setting this globally means a file that pulls in
# a Windows header indirectly cannot reintroduce the problem.
#
# WIN32_LEAN_AND_MEAN additionally keeps rarely-needed subsystem headers out,
# which shortens compile times.
if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# ── Source locations in warnings ─────────────────────────────────────────────
# Qt records the file and line behind a qWarning() only when this is defined, and
# defines it itself only in a debug build. Without it every warning in a Release
# build reaches core::Logger with no source location, which removes the first thing
# anybody asks for when reading the last lines before a crash.
#
# Directory scope rather than on a target, because the macro has to be set where the
# logging *calls* are compiled, not where the handler is — and nestdrive_http and
# nestdrive_db do not link nestdrive_core, so propagating it from there would record
# locations for some libraries and silently omit them for others. A gap that looks
# like information is worse than no information.
#
# Costs the __FILE__ strings in the binary, a few tens of kilobytes.
add_compile_definitions(QT_MESSAGELOGCONTEXT)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# ── Qt modules ───────────────────────────────────────────────────────────────
# NetworkAuth is NOT needed here.
# Qt6::Network covers QTcpServer, QTcpSocket, QSslSocket, QSslConfiguration.
# Qt links OpenSSL automatically when Network is requested on Windows/Linux.
find_package(Qt6 REQUIRED COMPONENTS Core Widgets Network Sql)

# ── Pure logic library ───────────────────────────────────────────────────────
# Parsing, path resolution and (later) permission resolution live here. These
# have no socket, filesystem-state or database dependency, which is what makes
# them testable without standing up a server. Both MyNAS and the test targets
# link this, so there is exactly one copy of the logic under test.
add_library(nestdrive_http STATIC
    src/http/RangeParser.h
    src/http/RangeParser.cpp
    src/http/PathResolver.h
    src/http/PathResolver.cpp
    src/http/RequestParser.h
    src/http/RequestParser.cpp
    src/http/MimeType.h
    src/http/MimeType.cpp
    src/http/Compression.h
    src/http/Compression.cpp
    src/http/HardwareTier.h
    src/http/HardwareTier.cpp
    src/http/AdmissionControl.h
    src/http/AdmissionControl.cpp
    src/http/Cookies.h
    src/http/Cookies.cpp

    # Transport: threading, sockets, TLS, framing and streaming.
    src/http/Router.h
    src/http/Connection.h
    src/http/Connection.cpp
    src/http/Worker.h
    src/http/Worker.cpp
    src/http/HttpServer.h
    src/http/HttpServer.cpp

)

# AUTOMOC is needed here now: Connection, Worker and HttpServer are QObjects.
set_target_properties(nestdrive_http PROPERTIES AUTOMOC ON)

target_link_libraries(nestdrive_http PUBLIC Qt6::Core Qt6::Network)

target_include_directories(nestdrive_http PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# ── Persistence library ──────────────────────────────────────────────────────
# Separate from nestdrive_http so the parsing tests do not drag in Qt6::Sql and
# its driver plugin.
add_library(nestdrive_db STATIC
    src/db/Database.h
    src/db/Database.cpp
    src/db/Migrations.h
    src/db/Migrations.cpp
    src/db/AuditLog.h
    src/db/AuditLog.cpp
)

target_link_libraries(nestdrive_db PUBLIC Qt6::Core Qt6::Sql)

target_include_directories(nestdrive_db PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# ── Authentication library ───────────────────────────────────────────────────
# Separate from the HTTP layer because none of it knows about sockets: password
# hashing, session bookkeeping and rate limiting are all testable with a temporary
# database and no server at all.
#
# Qt6::Network is here for QPasswordDigestor, which is where Qt keeps PBKDF2. It is
# an odd home for it, but using Qt's implementation beats hand-rolling the one kind
# of code that fails silently when it is wrong.
add_library(nestdrive_auth STATIC
    src/auth/PasswordHash.h
    src/auth/PasswordHash.cpp
    src/auth/LoginRateLimiter.h
    src/auth/LoginRateLimiter.cpp
    src/auth/SessionStore.h
    src/auth/SessionStore.cpp
    src/auth/UserStore.h
    src/auth/UserStore.cpp
    src/auth/Permissions.h
    src/auth/Permissions.cpp
    src/auth/PermissionStore.h
    src/auth/PermissionStore.cpp
)

target_link_libraries(nestdrive_auth PUBLIC nestdrive_db Qt6::Core Qt6::Network)

# ── Media library ────────────────────────────────────────────────────────────
# Image decoding, so Qt6::Gui lives here rather than in the transport layer.
add_library(nestdrive_media STATIC
    src/media/ThumbnailCache.h
    src/media/ThumbnailCache.cpp
    src/media/ThumbnailScanner.h
    src/media/ThumbnailScanner.cpp
    src/media/FrameExtractor.h
    src/media/FrameExtractor.cpp
    src/media/VideoTranscoder.h
    src/media/VideoTranscoder.cpp
    src/media/VideoStore.h
    src/media/VideoStore.cpp
)

set_target_properties(nestdrive_media PROPERTIES AUTOMOC ON)
target_link_libraries(nestdrive_media PUBLIC nestdrive_db Qt6::Core Qt6::Gui)

# ── Request handlers ─────────────────────────────────────────────────────────
# Kept separate so the parser and admission tests link only nestdrive_http and do
# not pull in Qt6::Gui, Qt6::Sql or their plugins.
add_library(nestdrive_handlers STATIC
    src/handlers/FileRouter.h
    src/handlers/FileRouter.cpp
    src/handlers/AuthHandler.h
    src/handlers/AuthHandler.cpp
    src/handlers/AuthGate.h
    src/handlers/AuthGate.cpp
)

target_link_libraries(nestdrive_handlers PUBLIC
    nestdrive_http
    nestdrive_media
    nestdrive_auth
)

# ── Application services library ─────────────────────────────────────────────
# Configuration, TLS material and the certificate lifecycle. Separate from the
# executable so tests can reach it: for the whole of v0.5 and v0.6 the TLS loader
# was compiled only into MyNAS, which is the direct reason three defects in it went
# unnoticed until a real certificate authority was involved.
#
# Deliberately free of Qt6::Widgets and Qt6::Sql — nothing here needs a window or a
# database, and keeping it that way is what lets the suites run without the Gui and
# Sql driver plugins.
add_library(nestdrive_core STATIC
    src/core/AppConfig/AppConfig.h
    src/core/AppConfig/AppConfig.cpp

    # Moved here from the executable in v0.7, because AppConfig needs it: config.ini
    # now lives in the per-user data directory rather than beside the executable, and
    # this is what knows where that is. Pure Qt6::Core, so it costs the suites
    # nothing.
    src/app/Paths.h
    src/app/Paths.cpp

    # What the Settings dialog edits, and the rules it is checked against. Here
    # rather than beside the dialog so a test can reach them: the dialog is in the
    # executable, which no suite links.
    src/core/Settings/SettingsDraft.h
    src/core/Settings/SettingsDraft.cpp
    src/core/Settings/SafeMode.h
    src/core/Settings/SafeMode.cpp

    src/core/Tls/TlsConfig.h
    src/core/Tls/TlsConfig.cpp
    src/core/Tls/TlsSelection.h
    src/core/Tls/TlsSelection.cpp
    src/core/Tls/Tailscale.h
    src/core/Tls/Tailscale.cpp
    src/core/Tls/CertRenewer.h
    src/core/Tls/CertRenewer.cpp

    # Working out how this machine is reachable, and asking the router to help.
    src/core/Net/Upnp.h
    src/core/Net/Upnp.cpp
    src/core/Net/ConnectionCheck.h
    src/core/Net/ConnectionCheck.cpp
    src/core/Net/ListenerProbe.h
    src/core/Net/ListenerProbe.cpp
    src/core/Net/LocalAddress.h
    src/core/Net/LocalAddress.cpp
    src/core/Net/ExternalReach.h
    src/core/Net/ExternalReach.cpp

    # What the internet sees this household as, polled and kept current. Separate
    # from DdnsUpdater because the address has to stay known to somebody who
    # publishes their hostname with No-IP's own client rather than with ours.
    src/core/Net/PublicAddress.h
    src/core/Net/PublicAddress.cpp
    src/core/Remote/RemoteMethod.h
    src/core/Remote/RemoteMethod.cpp
    src/core/Remote/RemoteDiagnostics.h
    src/core/Remote/RemoteDiagnostics.cpp

    # Whether a DDNS update is worth sending. Here rather than inside DdnsUpdater,
    # which lives in the executable and so had no test: an equality check buried in a
    # network callback suppressed every retry after a failure, and the hostname stayed
    # eleven days stale while the log reported it as unchanged.
    src/core/Remote/DdnsPush.h
    src/core/Remote/DdnsPush.cpp

    # Telling the owner the link, when it is a link that works from outside.
    src/core/Notify/LinkAnnouncement.h
    src/core/Notify/LinkAnnouncement.cpp
    src/core/Notify/SmtpClient.h
    src/core/Notify/SmtpClient.cpp

    # Making an installed build able to answer questions about itself. Before this,
    # every qInfo() and qWarning() in the project was formatted and then discarded:
    # a GUI build on Windows sends them to OutputDebugString and a macOS bundle
    # launched from Finder sends them to a stdout nobody is reading.
    src/core/Diagnostics/LogFormat.h
    src/core/Diagnostics/LogFormat.cpp
    src/core/Diagnostics/Logger.h
    src/core/Diagnostics/Logger.cpp
)

# CertRenewer, UpnpClient, ConnectionCheck, ListenerProbe and SmtpClient are QObjects
# with signals.
set_target_properties(nestdrive_core PROPERTIES AUTOMOC ON)

target_link_libraries(nestdrive_core PUBLIC Qt6::Core Qt6::Network)

# iphlpapi for GetBestRoute(), used by core::defaultGatewayAddress() to tell the
# router this machine actually routes through from another router that merely answers
# UPnP. Qt offers nothing for this, and the distinction is what stops a second router
# on the network being mistaken for the gateway.
if(WIN32)
    target_link_libraries(nestdrive_core PRIVATE iphlpapi)
endif()

# Read by app::configureApplicationMetadata(), which puts it in the window title.
target_compile_definitions(nestdrive_core PRIVATE
    NESTDRIVE_VERSION_STRING="${PROJECT_VERSION}"
    NESTDRIVE_BUILD_ID_STRING="${NESTDRIVE_BUILD_ID}"
)

target_include_directories(nestdrive_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Web interface, embedded so the binary needs no companion files. Plain ES modules
# with no bundler: a build step would add a Node toolchain for minification that
# gzip already largely covers, and type checking we are not using.
qt_add_resources(nestdrive_handlers "nestdrive_web"
    PREFIX "/web"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/web"
    FILES
        web/index.html
        web/app.js
        web/app.css
        web/login.html
)

# The icon, in one place for three jobs: the window and taskbar icon, the tray icon,
# and the favicon the browser asks for. Keeping a single copy matters because the
# alternative is a duplicate under web/ that is edited once and then disagrees with
# itself for a year.
#
# Under the /web prefix — rather than a prefix of its own — because FileRouter serves
# /_static/<name> from :/web/<name>, so this is what makes the favicon reachable at
# all. Qt reads the same resource for the window icon; a QIcon built from SVG scales
# to whatever size each use needs, which is why no PNG sizes are generated here.
#
# Aliased so the served URL is /_static/icon.svg rather than leaking the repository's
# filename into the web interface.
set_source_files_properties(packaging/nestdrive.svg
    PROPERTIES QT_RESOURCE_ALIAS "icon.svg")
set_source_files_properties(packaging/nestdrive-tray.svg
    PROPERTIES QT_RESOURCE_ALIAS "tray.svg")

qt_add_resources(nestdrive_handlers "nestdrive_icons"
    PREFIX "/web"
    FILES
        packaging/nestdrive.svg
        packaging/nestdrive-tray.svg
)

# ── Source files ─────────────────────────────────────────────────────────────
qt_add_executable(MyNAS
    src/main.cpp

    # src/app/Paths.* is in nestdrive_core, not here. Listing it in both would
    # compile it twice and fail the link on duplicate symbols.

    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/AccountDialog.h
    src/ui/AccountDialog.cpp
    src/ui/SettingsDialog.h
    src/ui/SettingsDialog.cpp
    src/ui/HelpDialog.h
    src/ui/HelpDialog.cpp
    src/ui/TrayManager.h
    src/ui/TrayManager.cpp

    src/core/FileServer/FileServer.h
    src/core/FileServer/FileServer.cpp

    src/core/DdnsUpdater/DdnsUpdater.h
    src/core/DdnsUpdater/DdnsUpdater.cpp
)

# The user guide, compiled into the binary so Help works with no network and no
# companion files. Rendered by HelpDialog with QTextEdit::setMarkdown(), which means
# docs/GUIDE.md is the single copy: the same bytes are read by anyone browsing the
# repository and by anyone pressing Help. Shipping generated HTML alongside it would
# be a second copy to keep in step, and the two would not stay in step.
qt_add_resources(MyNAS "nestdrive_docs"
    PREFIX "/docs"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/docs"
    FILES
        docs/GUIDE.md
)

# ── Include directories ───────────────────────────────────────────────────────
target_include_directories(MyNAS PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)

# ── Link libraries ────────────────────────────────────────────────────────────
# Qt6::Network brings QSslSocket, but which TLS library backs it is decided at
# runtime, not here: Qt uses OpenSSL when libssl/libcrypto can be loaded and falls
# back to Schannel on Windows otherwise. windeployqt does NOT ship the OpenSSL DLLs
# — that is a separate install — so a packaged build on Windows normally runs on
# Schannel. core::describeTlsBackend() logs which one it actually got, because this
# is a deployment property and guessing at it wastes time during a handshake bug.
target_link_libraries(MyNAS PRIVATE
    nestdrive_handlers
    nestdrive_media
    nestdrive_auth
    nestdrive_http
    nestdrive_db
    nestdrive_core
    Qt6::Core
    Qt6::Widgets
    Qt6::Network
    Qt6::Sql
)

# ── Measurement harness ──────────────────────────────────────────────────────
# Step 18's deliverable. Console target, built with the normal build so it cannot
# drift from the code it measures, and off by default so it costs a packaged build
# nothing.
option(NESTDRIVE_BUILD_BENCH "Build the measurement harness" ON)

if(NESTDRIVE_BUILD_BENCH)
    qt_add_executable(nestdrive_bench tools/bench/main.cpp)

    target_link_libraries(nestdrive_bench PRIVATE
        nestdrive_handlers
        nestdrive_media
        nestdrive_auth
        nestdrive_http
        nestdrive_db
        Qt6::Core
        Qt6::Gui          # QImage, for generating the synthetic photo set.
        Qt6::Network
        Qt6::Sql
    )

    # Resident set size comes from GetProcessMemoryInfo, which lives here.
    if(WIN32)
        target_link_libraries(nestdrive_bench PRIVATE psapi)
    endif()

    set_target_properties(nestdrive_bench PROPERTIES WIN32_EXECUTABLE FALSE)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
# On by default for a normal source build, off when MyNAS is consumed as a
# subproject. Run with: ctest --test-dir <build-dir> --output-on-failure
option(NESTDRIVE_BUILD_TESTS "Build the NestDrive unit tests" ON)

if(NESTDRIVE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ── Windows: hide console window in release builds ────────────────────────────
set_target_properties(MyNAS PROPERTIES
    WIN32_EXECUTABLE TRUE
)

# ── Copy cert + key next to the exe during build ──────────────────────────────
# AppConfig resolves relative certPath / keyPath against the executable's own
# directory, so the PEM files have to live beside MyNAS.exe rather than in the
# source tree.
#
# Both files are gitignored and are NOT present in a fresh clone — generate them
# with `sh scripts/gen-cert.sh`. The EXISTS check keeps a first build working
# before that has been done; without it, copy_if_different fails on the missing
# source and takes the whole build down. Re-run CMake configure after generating.
if(EXISTS "${CMAKE_SOURCE_DIR}/cert.pem" AND EXISTS "${CMAKE_SOURCE_DIR}/key.pem")
    add_custom_command(TARGET MyNAS POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/cert.pem"
            "${CMAKE_SOURCE_DIR}/key.pem"
            "$<TARGET_FILE_DIR:MyNAS>"
        COMMENT "Copying TLS certificate and key next to executable"
    )
else()
    message(STATUS
        "MyNAS: cert.pem / key.pem not found in the source root. "
        "HTTPS will be unavailable until you run 'sh scripts/gen-cert.sh' "
        "and re-run CMake configure. Plain HTTP on the LAN is unaffected.")
endif()

# ── Installing and packaging ─────────────────────────────────────────────────
# Everything below here exists so that `cmake --install` produces a tree a user
# could actually run, which is the input every packaging format needs. Until this
# section existed there were no install rules at all, so there was nothing to
# package on any platform.
#
# Deliberately NOT installed: cert.pem and key.pem. They are the self-signed pair
# scripts/gen-cert.sh makes for LAN development, and shipping one private key to
# every downloader would mean every install shared the same key — which is worse
# than having no certificate, because it looks like encryption and is not. A fresh
# install therefore serves plain HTTP on the LAN until the owner sets up one of the
# paths in docs/REMOTE-ACCESS.md, which is the correct default.
# Windows applications keep their DLLs beside the executable rather than in a bin/
# subdirectory. This has to be decided before GNUInstallDirs runs, and it has to be
# this variable rather than a destination of our own, because Qt's deployment script
# derives QT_DEPLOY_BIN_DIR from CMAKE_INSTALL_BINDIR and puts the Qt DLLs and qt.conf
# there. Setting only our own destination split the two: MyNAS.exe landed at the root
# and every DLL it needs landed in bin/, which produces an executable that cannot
# start and says nothing about why.
#
# FORCE because GNUInstallDirs caches the value, so an earlier configure in the same
# build directory would otherwise keep winning.
if(WIN32)
    set(CMAKE_INSTALL_BINDIR "."
        CACHE PATH "Where the executable and its libraries go" FORCE)
endif()

include(GNUInstallDirs)

# MACOSX_BUNDLE has to be set explicitly, and it is easy to believe otherwise.
# qt_add_executable() only sets it for you when the project has called
# qt_standard_project_setup(), which this one does not; without it the target builds
# as a plain Unix executable and every MACOSX_BUNDLE_* variable below is inert,
# because those only populate an Info.plist that is never produced.
#
# The way that surfaces is indirect. qt_generate_deploy_app_script() reports
# "Skipping runtime deployment steps ... Executable targets have to be app bundles",
# which reads like a limitation of Qt rather than a missing property here, and the
# install still succeeds — it just produces bin/MyNAS with no Qt frameworks beside it.
#
# The bundle identifier in particular is not cosmetic: macOS keys permission grants
# (Files and Folders, Local Network) to it, so changing it later makes every existing
# user re-approve access.
set_target_properties(MyNAS PROPERTIES
    MACOSX_BUNDLE                      TRUE
    MACOSX_BUNDLE_BUNDLE_NAME          "NestDrive"
    MACOSX_BUNDLE_GUI_IDENTIFIER       "net.nestdrive.app"
    MACOSX_BUNDLE_BUNDLE_VERSION       "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
)

# ── The icon the operating system shows for the file ─────────────────────────
# Distinct from QApplication::setWindowIcon(), which only covers the application
# while it is running. Explorer, the Start Menu, Finder and the Dock read the icon
# out of the file itself, and neither reads SVG: Windows needs a .ico compiled into
# the executable as a resource, macOS an .icns inside the bundle.
#
# Both are generated from packaging/nestdrive.svg during packaging rather than
# committed, so they cannot drift from the artwork — see .github/workflows/release.yml.
# A source build without them is not an error; the window icon still works and only
# the file's own icon is the generic one.
# A host tool rather than an external program, for the reason given at the top of
# tools/mkicon/main.cpp: every external dependency added to packaging so far has
# broken a release. Qt can write both .ico and .icns itself, so nothing needs
# installing on any build machine or runner.
#
# Console target, and excluded from ALL so a build that does not need an icon does not
# pay for it — the custom commands below depend on it directly, which is what causes
# it to be built when it is actually wanted.
set(NESTDRIVE_ICON_SVG "${CMAKE_CURRENT_SOURCE_DIR}/packaging/nestdrive.svg")

if(WIN32 OR APPLE)
    qt_add_executable(nestdrive_mkicon EXCLUDE_FROM_ALL tools/mkicon/main.cpp)
    target_link_libraries(nestdrive_mkicon PRIVATE Qt6::Core Qt6::Gui)
    set_target_properties(nestdrive_mkicon PROPERTIES
        WIN32_EXECUTABLE FALSE
        MACOSX_BUNDLE    FALSE)

    # ── Running it needs Qt's own DLLs findable, and that is not a given ──────
    #
    # This is the only build step in the project that *runs* a freshly-built Qt
    # application, and on Windows that means Qt6Core.dll and Qt6Gui.dll have to be
    # resolvable by the loader before main() is reached. Everything else Qt-related
    # in the build — moc, uic, rcc — is invoked by absolute path, so a build
    # environment has no reason to put Qt's bin directory on PATH, and Qt Creator's
    # build step does not.
    #
    # The result was a build that failed in the IDE and nowhere else:
    #
    #     [ 83%] Generating the Windows application icon from packaging/nestdrive.svg
    #     jom: ...\CMakeFiles\MyNAS.dir\build.make [nestdrive.ico] Error 2
    #
    # with no further explanation, because the process never started: the loader
    # error is not something the program can report. A command line run with Qt on
    # PATH — which is how this was always verified, and how install-qt-action leaves
    # the CI runners — succeeds, so neither local verification nor CI could see it.
    #
    # Prepended rather than replacing PATH: on a MinGW toolchain the tool also needs
    # libgcc, libstdc++ and libwinpthread from the compiler's own bin directory, and
    # replacing PATH outright would trade this failure for that one.
    #
    # The semicolons are escaped because the value has to survive as a single
    # argument. Unescaped, CMake reads them as list separators and the one PATH
    # argument becomes a dozen arguments to the program.
    string(REPLACE ";" "\\;" NESTDRIVE_HOST_PATH "$ENV{PATH}")

    set(NESTDRIVE_MKICON
        "${CMAKE_COMMAND}" -E env
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>\\;${NESTDRIVE_HOST_PATH}"
        "$<TARGET_FILE:nestdrive_mkicon>")
endif()

if(WIN32)
    set(NESTDRIVE_ICO "${CMAKE_CURRENT_BINARY_DIR}/nestdrive.ico")

    # 256px, which is the largest size the Windows shell uses. Only one size is
    # written; Windows downscales it for the 16 and 32px cases. A hand-tuned 16px
    # entry would be crisper, but it would also mean a multi-image ICO writer that Qt
    # does not provide and this does not need.
    add_custom_command(
        OUTPUT  "${NESTDRIVE_ICO}"
        COMMAND ${NESTDRIVE_MKICON} "${NESTDRIVE_ICON_SVG}" "${NESTDRIVE_ICO}" 256
        DEPENDS nestdrive_mkicon "${NESTDRIVE_ICON_SVG}"
        COMMENT "Generating the Windows application icon from packaging/nestdrive.svg"
        VERBATIM
    )

    # A .rc is the only way to put an icon in a Windows executable — the linker reads
    # it from a compiled resource, and there is no CMake property for it. IDI_ICON1 is
    # the conventional first icon, which is the one the shell displays.
    #
    # Written into the binary directory beside the .ico so the relative reference
    # inside it resolves, whichever directory the resource compiler is invoked from.
    set(NESTDRIVE_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/nestdrive_icon.rc")
    file(WRITE "${NESTDRIVE_ICON_RC}" "IDI_ICON1 ICON \"nestdrive.ico\"\n")

    # The .rc does not itself depend on the .ico as far as the build graph is
    # concerned, so the generated file is attached to the target explicitly. Without
    # this the first build races: the resource compiler can run before the icon exists.
    set_source_files_properties("${NESTDRIVE_ICO}" PROPERTIES GENERATED TRUE)
    target_sources(MyNAS PRIVATE "${NESTDRIVE_ICON_RC}" "${NESTDRIVE_ICO}")

elseif(APPLE)
    set(NESTDRIVE_ICNS "${CMAKE_CURRENT_BINARY_DIR}/nestdrive.icns")

    # Through the same wrapper as Windows, though macOS does not need it: CMake bakes
    # an rpath into the build-tree binary, so the Qt frameworks are found without
    # help. Using one form for both means there is no second code path to be wrong.
    add_custom_command(
        OUTPUT  "${NESTDRIVE_ICNS}"
        COMMAND ${NESTDRIVE_MKICON} "${NESTDRIVE_ICON_SVG}" "${NESTDRIVE_ICNS}" 1024
        DEPENDS nestdrive_mkicon "${NESTDRIVE_ICON_SVG}"
        COMMENT "Generating the macOS application icon from packaging/nestdrive.svg"
        VERBATIM
    )

    # Both required, and neither does the other's job: MACOSX_PACKAGE_LOCATION is what
    # copies the file into Contents/Resources, while MACOSX_BUNDLE_ICON_FILE only
    # records the filename in Info.plist. Setting the second alone names a file that
    # was never put in the bundle, and Finder falls back to the generic icon with no
    # warning anywhere.
    set_source_files_properties("${NESTDRIVE_ICNS}" PROPERTIES
        GENERATED               TRUE
        MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(MyNAS PRIVATE "${NESTDRIVE_ICNS}")
    set_target_properties(MyNAS PROPERTIES MACOSX_BUNDLE_ICON_FILE "nestdrive.icns")
endif()

install(TARGETS MyNAS
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

# The desktop entry and icon are what turn a binary into something a Linux desktop
# will show in its launcher, and linuxdeploy reads both out of the installed tree to
# build the AppImage. Installing them (rather than passing them to linuxdeploy on the
# command line) means a plain `make install` on Linux also produces a usable desktop
# integration.
if(UNIX AND NOT APPLE)
    install(FILES packaging/linux/nestdrive.desktop
            DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
    install(FILES packaging/nestdrive.svg
            DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/apps")
endif()

# Qt's own deployment, which runs windeployqt or macdeployqt as part of
# `cmake --install`. Using Qt's wrapper rather than calling those tools directly means
# the plugin set is chosen by the toolchain that did the build, so a Qt upgrade cannot
# leave the package missing a plugin nobody remembered to list.
#
# Linux is excluded on purpose: there the equivalent job is done by linuxdeploy with
# its Qt plugin, and running both would deploy the same libraries twice with different
# ideas about where the QPA plugin path should point.
if(WIN32 OR APPLE)
    qt_generate_deploy_app_script(
        TARGET MyNAS
        OUTPUT_SCRIPT nestdrive_deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
    )

    # QT_DEPLOY_BIN_DIR has to be set here, and the documentation is wrong about why
    # it does not need to be: the QtDeploySupport.cmake that Qt 6.10 generates falls
    # back to a literal "bin" and never looks at CMAKE_INSTALL_BINDIR. Without this
    # line the Windows install puts MyNAS.exe at the prefix root and every Qt DLL it
    # links, plus the generated qt.conf, into bin/ — so the executable cannot find
    # Qt6Core.dll and dies before main() with a loader error naming no cause.
    #
    # install(CODE) rather than a plain set(), because the value is needed in the
    # install script's scope at install time, not at configure time. It has to come
    # before the install(SCRIPT) that consumes it.
    install(CODE "set(QT_DEPLOY_BIN_DIR \"${CMAKE_INSTALL_BINDIR}\")")
    install(SCRIPT "${nestdrive_deploy_script}")
endif()

# CPack, for the Windows installer only. NSIS is preinstalled on GitHub's Windows
# runners, so this costs no extra setup there; macOS and Linux are packaged by their
# own native tools in .github/workflows/release.yml, because a .dmg and an AppImage
# are each one command and CPack's generators for them add a layer without removing one.
set(CPACK_PACKAGE_NAME            "NestDrive")
set(CPACK_PACKAGE_VENDOR          "NestDrive")
set(CPACK_PACKAGE_VERSION         "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Your own storage, reachable from anywhere")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "NestDrive")
set(CPACK_PACKAGE_FILE_NAME       "NestDrive-${PROJECT_VERSION}-windows-x64")

# Creates the Start Menu shortcut. The directory has to be named explicitly because
# NSIS looks in bin/ by default, and the layout above puts the executable at the root.
set(CPACK_PACKAGE_EXECUTABLES        "MyNAS;NestDrive")
set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
set(CPACK_NSIS_PACKAGE_NAME          "NestDrive")
set(CPACK_NSIS_DISPLAY_NAME          "NestDrive ${PROJECT_VERSION}")

# ── Upgrading in place, without asking ──────────────────────────────────────
# Stable across versions, and set explicitly rather than left to CPack's default of
# CPACK_PACKAGE_INSTALL_DIRECTORY. The default happens to be right — "NestDrive",
# with no version in it — but an upgrade finding the previous install depends
# entirely on this key not moving, and a default that silently changed between CMake
# releases would break that in a way nothing would report.
set(CPACK_PACKAGE_INSTALL_REGISTRY_KEY "NestDrive")

# OFF, and the previous version is cleared out by the preinstall block below instead.
#
# ON does work: CPack's template reads the uninstall string, runs the old uninstaller
# with /S, and that part is correct. What it also does is stop and ask first —
#
#     NestDrive is already installed.
#     Do you want to uninstall the old version before installing the new one?
#
# — which is a question nobody installing an update has the information to answer, and
# which reads as though saying No were a supported way to upgrade. It is not: leaving
# the old files in place is how the previous version's Qt DLLs end up beside the new
# executable, and a stale DLL fails at load time with a message naming neither
# version. So the question has only one right answer, and it should not be asked.
#
# The prompt lives in the template's .onInit and no CPACK_NSIS_* variable removes it,
# so the alternative was to vendor a thousand-line NSIS.template.in into this
# repository and keep it in step with whatever CMake the runner installs. Clearing
# the directory ourselves is a dozen lines in a hook that already exists.
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL OFF)

# ── Closing the running application before replacing it ──────────────────────
# The defect this fixes, reported against v0.7's installer:
#
#     Error opening file for writing:
#     C:\Program Files\NestDrive\MyNAS.exe
#     Abort / Retry / Ignore
#
# Windows will not let a running executable be overwritten, and NestDrive is a
# program that is *routinely* running when its own upgrade is started: closing the
# window leaves it in the notification area — see src/ui/TrayManager.cpp and the
# setQuitOnLastWindowClosed(false) in src/main.cpp — so the usual "I closed it
# first" is not enough. Nothing in NSIS's own message says any of that, so the
# installer looked broken rather than blocked.
#
# ENABLE_UNINSTALL_BEFORE_INSTALL above does not cover it. That runs the previous
# version's uninstaller from .onInit, and its Delete of a locked file fails silently
# — so the install proceeds and hits the same lock a moment later.
#
# ── Two constraints on how this is written ───────────────────────────────────
#
# 1. A CMake bracket argument, [[ ]], so nothing here is interpreted on the way into
#    the variable.
#
#    That is necessary and *not* sufficient, which is the part that cost a failed
#    release. The value travels through CMake twice: once into CPackConfig.cmake, and
#    again when `cpack` re-reads that file as CMake. The bracket argument only covers
#    the first trip. On the second, the value is an ordinary quoted argument, so CMake
#    applies quoted-argument escapes to it — and `\n` is one of them.
#
#    So an NSIS newline written the obvious way, `$\n`, arrives in CPackConfig.cmake
#    intact and is then turned into a `$` followed by a real line break before makensis
#    ever sees it. NSIS strings cannot span lines, so the MessageBox below came out
#    split across five of them and the installer failed to compile with
#    "Problem running NSIS command" and the reason only in NSISOutput.log.
#
#    It is written `$\\n` here for that reason: CPackConfig.cmake then holds `$\\n`,
#    cpack's re-read collapses `\\` to `\`, and makensis receives `$\n`.
#
#    The same applies to every CMake escape — `\\`, `\"`, `\t`, `\;`, `\$` and a
#    backslash before a newline. Any backslash added to these blocks has to be
#    doubled. Checked by scripts/check-nsis-escapes.cmake, which performs the same
#    round trip and fails the build if an escape does not survive it.
#
# 2. NSIS single-quoted strings only, never double quotes, and no backslash line
#    continuations. Both of those are the awkward part, and neither is a style
#    preference: CPack writes these variables into CPackConfig.cmake as
#    `set(VAR "<value>")` *without escaping anything in the value*, and cpack then
#    parses that file as CMake. A double quote in here therefore closes the CMake
#    string early and the rest of the script is re-parsed as stray arguments, which
#    produces a mangled installer rather than an error. A `\` before a newline is a
#    CMake line continuation and is silently eaten.
#
#    This was caught by reading the generated CPackConfig.cmake, after `cpack -G NSIS`
#    emitted four "argument not separated from preceding token" developer warnings
#    that are easy to scroll past. NSIS treats '...' exactly like "..." and still
#    expands `$\n` inside it, so nothing is lost by the restriction.
set(CPACK_NSIS_EXTRA_PREINSTALL_COMMANDS [[
  ; taskkill exits 0 only when it found a process to signal, and 128 when there was
  ; none, so this is the detection as well as the polite first attempt. Nothing needs
  ; installing for it either: taskkill ships with Windows, unlike the nsProcess
  ; plugin, and every packaging step added here that needed something on the runner
  ; has broken a release.
  DetailPrint 'Checking whether NestDrive is running...'
  nsExec::ExecToLog 'taskkill /IM MyNAS.exe'
  Pop $0
  StrCmp $0 '0' 0 nestdrive_not_running
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION 'NestDrive is still running and has to close before it can be replaced.$\\n$\\nLook for it in the notification area if its window is already shut.$\\n$\\nAny transfer in progress will stop.' /SD IDOK IDOK nestdrive_stop
    Abort 'Installation cancelled: NestDrive is still running.'
  nestdrive_stop:
    ; The graceful request above sends the window a close message, which the tray
    ; handler answers by hiding rather than quitting, so on its own it leaves the
    ; process alive and the file locked. Give it a moment to shut down cleanly, then
    ; insist.
    Sleep 2000
    nsExec::ExecToLog 'taskkill /F /IM MyNAS.exe /T'
    Pop $0
    Sleep 1000
  nestdrive_not_running:

  ; ── Clear the previous version out, without asking ────────────────────────
  ; What CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL would do, minus the question.
  ; See the note above that variable for why the question has only one right answer.
  ;
  ; Guarded on our own executable being there, so this can never empty a directory
  ; somebody chose that NestDrive had not previously been installed into.
  ;
  ; Nothing the owner made is in here. config.ini, the database, the thumbnail cache,
  ; the managed certificate and the logs all live under %APPDATA%\\NestDrive — see
  ; app::paths::dataDirectory() — which is untouched by this and by the uninstaller.
  ; That separation is why clearing the install tree is safe at all.
  IfFileExists '$INSTDIR\\MyNAS.exe' 0 nestdrive_no_previous
    DetailPrint 'Removing the previous version...'
    ; Out of the directory before removing it: the core installation section has
    ; already made $INSTDIR the working directory, and Windows will not delete a
    ; directory that a process is sitting in. SetOutPath restores it afterwards and
    ; recreates it, which is what the file copy that follows expects.
    SetOutPath '$TEMP'
    RMDir /r '$INSTDIR'
    SetOutPath '$INSTDIR'
  nestdrive_no_previous:
]])

# The same thing for the uninstaller, which otherwise leaves MyNAS.exe and the
# install directory behind and reports success. Placed at the top of the uninstall
# section, before the file deletions.
set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS [[
  DetailPrint 'Closing NestDrive if it is running...'
  nsExec::ExecToLog 'taskkill /IM MyNAS.exe'
  Pop $0
  StrCmp $0 '0' 0 nestdrive_uninstall_clear
    Sleep 2000
    nsExec::ExecToLog 'taskkill /F /IM MyNAS.exe /T'
    Pop $0
    Sleep 1000
  nestdrive_uninstall_clear:
]])

include(CPack)