# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options(-Wno-format)
# Version comparée par l'OTA à celle publiée sur Mission Control : à
# incrémenter à chaque publication (scripts/publish-ota.sh).
set(PROJECT_VER "1.1.0")
project(mission_control_kiosk)
