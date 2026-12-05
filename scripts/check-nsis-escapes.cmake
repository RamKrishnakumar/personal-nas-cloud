# Checks that the NSIS commands in CPackConfig.cmake survive being read back.
#
#   usage: cmake -DCONFIG=build/CPackConfig.cmake -P scripts/check-nsis-escapes.cmake
#
# ── What this catches, and why it is not obvious ─────────────────────────────
#
# The NSIS fragments in CMakeLists.txt travel through CMake twice. First into
# CPackConfig.cmake, which `include(CPack)` writes as `set(VAR "<value>")` with the
# value copied in verbatim. Then again when `cpack` reads that file back as CMake, at
# which point the value is an ordinary quoted argument and CMake applies
# quoted-argument escapes to it.
#
# The bracket argument the fragments are written with, [[ ]], protects the first trip
# and not the second. So `$\n` — the NSIS newline, which is what the fragments
# obviously want to say — arrives in CPackConfig.cmake intact and is then turned into
# a `$` followed by a real line break before makensis ever sees it. NSIS strings
# cannot span lines, so the script fails to compile, and CPack reports only
#
#     CPack Error: Problem running NSIS command
#
# with the actual reason in a log file inside the build tree. The first time this
# happened it took a release failure to notice, because reading CPackConfig.cmake
# shows the escape still present: the damage happens on the way back out.
#
# This runs the same round trip and fails if an escape did not survive it, which is
# the part no amount of reading either file reveals.
#
# ── Why a newline is the thing checked for ───────────────────────────────────
#
# Not the presence of `$\n`, which would only ever test today's wording. A bare line
# break inside a single-quoted NSIS string is the actual defect, whatever produced
# it, and it is detectable without knowing what the strings are meant to say.

cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED CONFIG)
    message(FATAL_ERROR
        "check-nsis-escapes: pass -DCONFIG=<path to CPackConfig.cmake>")
endif()

if(NOT EXISTS "${CONFIG}")
    message(FATAL_ERROR "check-nsis-escapes: no such file: ${CONFIG}")
endif()

# Read exactly as cpack will: as CMake. This is the step that applies the escapes.
include("${CONFIG}")

set(blocks
    CPACK_NSIS_EXTRA_PREINSTALL_COMMANDS
    CPACK_NSIS_EXTRA_INSTALL_COMMANDS
    CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS
)

set(problems "")

foreach(block IN LISTS blocks)
    if(NOT DEFINED ${block})
        continue()
    endif()

    string(REPLACE "\n" ";" lines "${${block}}")

    set(number 0)

    foreach(line IN LISTS lines)
        math(EXPR number "${number} + 1")

        # An odd number of single quotes means a string was opened on this line and
        # not closed on it — which, since NSIS has no line continuation inside
        # strings, means the line break is inside the string.
        #
        # Counted rather than parsed because the alternative is a small NSIS parser,
        # and the only thing that needs deciding is whether the quotes balance.
        string(REGEX MATCHALL "'" quotes "${line}")
        list(LENGTH quotes count)
        math(EXPR odd "${count} % 2")

        if(NOT odd EQUAL 0)
            string(STRIP "${line}" shown)
            list(APPEND problems
                 "  ${block}, line ${number}: unterminated string\n"
                 "    ${shown}\n")
        endif()
    endforeach()
endforeach()

if(problems)
    string(REPLACE ";" "" report "${problems}")

    message(FATAL_ERROR
        "An NSIS string does not survive being read back out of CPackConfig.cmake.\n"
        "\n${report}"
        "\nAlmost certainly a CMake escape that needs doubling. `$\\n` in the NSIS\n"
        "fragments has to be written `$\\\\n` in CMakeLists.txt, because cpack reads\n"
        "CPackConfig.cmake as CMake and collapses the escape on the way through.\n"
        "See the note above CPACK_NSIS_EXTRA_PREINSTALL_COMMANDS in CMakeLists.txt.\n")
endif()

message(STATUS "check-nsis-escapes: NSIS fragments survive the round trip")
