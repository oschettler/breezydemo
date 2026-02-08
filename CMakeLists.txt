cmake_minimum_required(VERSION 3.16)

# Override vterm dimensions to match 800x480 display (100x30 chars @ 8x16 font)
# Must be set before project() to affect all components including breezybox
add_compile_definitions(VTERM_COLS=100 VTERM_ROWS=30)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(breezybox_example)
