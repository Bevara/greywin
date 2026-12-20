cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(GREYWIN_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/greywin.c
)

SET(GREYWIN_LIBS)

SET(GREYWIN_INC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_filter(greywin
        "${GREYWIN_SRC}"
        "${GREYWIN_LIBS}"
        []
        ""
        "${GREYWIN_INC}"
        ""
        "1")
