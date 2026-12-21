cmake_minimum_required(VERSION 3.16)
project(Lang VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /utf-8)
else()
    add_compile_options(-Wall -Wextra -pedantic)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

set(LANG_SOURCES
    src/ast.cpp
    src/ast_printer.cpp
    src/interpreter.cpp
    src/interpreter_stmt.cpp
    src/ir_generator.cpp
    src/lexer.cpp
    src/main.cpp
    src/parser.cpp
    src/parser_expr.cpp
)

set(LANG_HEADERS
    include/ast.h
    include/ast_printer.h
    include/interpreter.h
    include/ir_generator.h
    include/lexer.h
    include/parser.h
)

add_executable(lang ${LANG_SOURCES} ${LANG_HEADERS})
target_include_directories(lang PRIVATE include)

set(CFRONT_LEXER_SOURCES
    src/cfront/diagnostic.cpp
    src/cfront/lexer.cpp
    src/cfront/token.cpp
)

set(CFRONT_LEXER_HEADERS
    include/cfront/diagnostic.hpp
    include/cfront/lexer.hpp
    include/cfront/source_location.hpp
    include/cfront/token.hpp
)

add_library(cfront_lexer STATIC ${CFRONT_LEXER_SOURCES} ${CFRONT_LEXER_HEADERS})
target_include_directories(cfront_lexer PUBLIC include)

set(CFRONT_AST_PARSER_SOURCES
    src/cfront/ast.cpp
    src/cfront/parser.cpp
)

set(CFRONT_AST_PARSER_HEADERS
    include/cfront/ast.hpp
    include/cfront/parser.hpp
)

add_library(cfront_ast_parser STATIC
    ${CFRONT_AST_PARSER_SOURCES}
    ${CFRONT_AST_PARSER_HEADERS}
)
target_include_directories(cfront_ast_parser PUBLIC include)
target_link_libraries(cfront_ast_parser PUBLIC cfront_lexer)

set(CFRONT_SEMANTIC_SOURCES
    src/cfront/semantic_types.cpp
    src/cfront/symbol_table.cpp
    src/cfront/semantic_model.cpp
    src/cfront/semantic_analyzer.cpp
    src/cfront/semantic_expression.cpp
)

set(CFRONT_SEMANTIC_HEADERS
    include/cfront/semantic_types.hpp
    include/cfront/symbol_table.hpp
    include/cfront/semantic_model.hpp
    include/cfront/semantic_analyzer.hpp
)

add_library(cfront_semantic STATIC
    ${CFRONT_SEMANTIC_SOURCES}
    ${CFRONT_SEMANTIC_HEADERS}
    src/cfront/semantic_analyzer_internal.hpp
)
target_include_directories(cfront_semantic PUBLIC include)
target_link_libraries(cfront_semantic PUBLIC cfront_ast_parser)

add_library(cfront_tac_types STATIC
    src/cfront/tac_types.cpp
    include/cfront/tac_types.hpp
)
target_include_directories(cfront_tac_types PUBLIC include)
target_link_libraries(cfront_tac_types PUBLIC cfront_semantic)

add_library(cfront_tac_generator STATIC
    src/cfront/tac_generator.cpp
    src/cfront/tac_generator_body.cpp
    src/cfront/tac_generator_expression.cpp
    src/cfront/tac_generator_function.cpp
    src/cfront/tac_generator_internal.hpp
    include/cfront/tac_generator.hpp
)
target_include_directories(cfront_tac_generator PUBLIC include)
target_link_libraries(cfront_tac_generator PUBLIC cfront_tac_types)

add_library(cfront_ir_verifier STATIC
    src/cfront/ir_verifier.cpp
    include/cfront/ir_verifier.hpp
)
target_include_directories(cfront_ir_verifier PUBLIC include)
target_link_libraries(cfront_ir_verifier PUBLIC cfront_tac_types)

add_library(cfront_tac_printer STATIC
    src/cfront/tac_printer.cpp
    include/cfront/tac_printer.hpp
)
target_include_directories(cfront_tac_printer PUBLIC include)
target_link_libraries(cfront_tac_printer PUBLIC cfront_ir_verifier)

add_executable(cfront src/cfront/cfront_main.cpp)
target_include_directories(cfront PRIVATE include)
target_link_libraries(cfront PRIVATE
    cfront_tac_printer
    cfront_ir_verifier
    cfront_tac_generator
    cfront_tac_types
    cfront_semantic
    cfront_ast_parser
    cfront_lexer
)

set_target_properties(lang PROPERTIES
    OUTPUT_NAME "lang"
    DEBUG_POSTFIX "_d"
)

target_compile_definitions(lang PRIVATE
    $<$<CONFIG:Debug>:DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

install(TARGETS lang cfront
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

install(DIRECTORY include/
    DESTINATION include
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
)

install(DIRECTORY examples/
    DESTINATION share/lang/examples
)

install(FILES README.md LICENSE
    DESTINATION share/lang
)

set(CPACK_PACKAGE_NAME "Lang")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Lang Compiler - Lightweight DSL Compiler and Interpreter")
set(CPACK_PACKAGE_VENDOR "Lang Compiler Project")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
include(CPack)

add_custom_target(clean-output
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_SOURCE_DIR}/output
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/output
    COMMENT "Cleaning output directory"
)

include(CTest)
if(BUILD_TESTING)
    add_executable(value_state_tests
        tests/value_state_tests.cpp
        src/interpreter.cpp
        src/interpreter_stmt.cpp
    )
    target_include_directories(value_state_tests PRIVATE include)
    set_target_properties(value_state_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_value_state COMMAND $<TARGET_FILE:value_state_tests>)
    set_tests_properties(test_value_state PROPERTIES TIMEOUT 30)

    # cfront component tests remain independent executables. Parser tests are
    # registered with CTest so the array grammar is exercised in normal runs.
    add_executable(cfront_lexer_tests tests/cfront_lexer_tests.cpp)
    target_link_libraries(cfront_lexer_tests PRIVATE cfront_lexer)
    set_target_properties(cfront_lexer_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_parser_tests tests/cfront_parser_tests.cpp)
    target_link_libraries(cfront_parser_tests PRIVATE cfront_ast_parser)
    set_target_properties(cfront_parser_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_cfront_parser COMMAND $<TARGET_FILE:cfront_parser_tests>)
    set_tests_properties(test_cfront_parser PROPERTIES TIMEOUT 30)

    add_executable(cfront_semantic_tests tests/cfront_semantic_tests.cpp)
    target_link_libraries(cfront_semantic_tests PRIVATE cfront_semantic)
    set_target_properties(cfront_semantic_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_cfront_semantic COMMAND $<TARGET_FILE:cfront_semantic_tests>)
    set_tests_properties(test_cfront_semantic PROPERTIES TIMEOUT 30)

    add_executable(cfront_tac_types_tests tests/cfront_tac_types_tests.cpp)
    target_link_libraries(cfront_tac_types_tests PRIVATE cfront_tac_types)
    set_target_properties(cfront_tac_types_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_tac_generator_tests tests/cfront_tac_generator_tests.cpp)
    target_include_directories(cfront_tac_generator_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_generator_tests PRIVATE cfront_tac_generator)
    set_target_properties(cfront_tac_generator_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_tac_array_tests tests/cfront_tac_array_tests.cpp)
    target_include_directories(cfront_tac_array_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_array_tests PRIVATE cfront_tac_generator)
    set_target_properties(cfront_tac_array_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_cfront_tac_array COMMAND $<TARGET_FILE:cfront_tac_array_tests>)
    set_tests_properties(test_cfront_tac_array PROPERTIES TIMEOUT 30)

    add_executable(cfront_tac_expression_tests tests/cfront_tac_expression_tests.cpp)
    target_include_directories(cfront_tac_expression_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_expression_tests PRIVATE cfront_tac_generator)
    set_target_properties(cfront_tac_expression_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_tac_body_tests tests/cfront_tac_body_tests.cpp)
    target_include_directories(cfront_tac_body_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_body_tests PRIVATE cfront_tac_generator)
    set_target_properties(cfront_tac_body_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_tac_loop_tests tests/cfront_tac_loop_tests.cpp)
    target_include_directories(cfront_tac_loop_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_loop_tests PRIVATE cfront_tac_generator)
    set_target_properties(cfront_tac_loop_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    add_executable(cfront_ir_verifier_tests tests/cfront_ir_verifier_tests.cpp)
    target_include_directories(cfront_ir_verifier_tests PRIVATE src/cfront)
    target_link_libraries(cfront_ir_verifier_tests PRIVATE
        cfront_ir_verifier
        cfront_tac_generator
    )
    set_target_properties(cfront_ir_verifier_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_cfront_ir_verifier COMMAND $<TARGET_FILE:cfront_ir_verifier_tests>)
    set_tests_properties(test_cfront_ir_verifier PROPERTIES TIMEOUT 30)

    add_executable(cfront_tac_printer_tests tests/cfront_tac_printer_tests.cpp)
    target_include_directories(cfront_tac_printer_tests PRIVATE src/cfront)
    target_link_libraries(cfront_tac_printer_tests PRIVATE
        cfront_tac_printer
        cfront_ir_verifier
        cfront_tac_generator
    )
    set_target_properties(cfront_tac_printer_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME test_cfront_tac_printer COMMAND $<TARGET_FILE:cfront_tac_printer_tests>)
    set_tests_properties(test_cfront_tac_printer PROPERTIES TIMEOUT 30)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        foreach(test_suite lexer parser ir cli interpreter)
            add_test(
                NAME test_${test_suite}
                COMMAND
                    ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.py
                    --exe $<TARGET_FILE:lang>
                    --suite ${test_suite}
            )
            set_tests_properties(test_${test_suite} PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                TIMEOUT 60
            )
        endforeach()
        add_test(
            NAME test_differential
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/differential_tests.py
                --exe $<TARGET_FILE:lang>
        )
        add_test(
            NAME test_integer_boundary
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/integer_boundary_tests.py
                --exe $<TARGET_FILE:lang>
        )
        set_tests_properties(test_differential test_integer_boundary PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            TIMEOUT 180
        )
        add_custom_target(cfront_cli_tests
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/cfront_cli_tests.py
                --exe $<TARGET_FILE:cfront>
            DEPENDS cfront
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            USES_TERMINAL
        )
        add_custom_target(cfront_v1_core_tests
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/cfront_v1_core_tests.py
                --exe $<TARGET_FILE:cfront>
            DEPENDS cfront
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            USES_TERMINAL
        )
        add_test(
            NAME test_cfront_array_vm
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/cfront_array_vm_tests.py
        )
        add_test(
            NAME test_cfront_array_e2e
            COMMAND
                ${Python3_EXECUTABLE} -B
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/cfront_array_e2e_tests.py
                --exe $<TARGET_FILE:cfront>
        )
        set_tests_properties(
            test_cfront_array_vm test_cfront_array_e2e
            PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                TIMEOUT 60
        )
    else()
        message(WARNING "Python 3 was not found; system tests are disabled")
    endif()
endif()
