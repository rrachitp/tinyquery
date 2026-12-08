set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_library(tinyquery_ui STATIC
  MainWindow.cpp MainWindow.h Pages.h QueryPage.cpp InsightPages.cpp ToolPages.cpp SampleData.cpp SampleData.h resources.qrc)
target_link_libraries(tinyquery_ui PUBLIC tinyquery_core kit_ui Qt6::Widgets)
target_include_directories(tinyquery_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
target_compile_options(tinyquery_ui PRIVATE ${KIT_UI_WARNINGS})
target_compile_definitions(tinyquery_ui PUBLIC TQ_SOURCE_SLT_DIR="${PROJECT_SOURCE_DIR}/tests/slt")

if(WIN32)
  set(APP_ICON ${CMAKE_CURRENT_SOURCE_DIR}/tinyquery.rc)
endif()
add_executable(tinyquery WIN32 main.cpp ${APP_ICON})
target_link_libraries(tinyquery PRIVATE tinyquery_ui)
target_compile_options(tinyquery PRIVATE ${KIT_UI_WARNINGS})
