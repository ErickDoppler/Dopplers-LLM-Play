cmake_minimum_required(VERSION 3.20)
project(DopplersLLMPlay CXX RC)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
# The models run in STRATA's engines (downloaded by the app into DATA\strata), so nothing is linked from them.
# third_party/webview2 holds the Microsoft.Web.WebView2 NuGet package (header and loader DLL).
file(GLOB_RECURSE PLAY_SRC CONFIGURE_DEPENDS src/*.cpp)
add_executable(DopplersLLMPlay WIN32 ${PLAY_SRC} src/app.rc)
set_property(SOURCE src/app.rc APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/src/web/index.html ${CMAKE_SOURCE_DIR}/src/version.h
             ${CMAKE_SOURCE_DIR}/src/icons/app.ico ${CMAKE_SOURCE_DIR}/src/icons/favicon.png)
# the app runs its voice models itself (src/tts): that arithmetic is worth the heavier optimisation
file(GLOB TTS_SRC src/tts/*.cpp)
set_source_files_properties(${TTS_SRC} PROPERTIES COMPILE_OPTIONS -O3)
target_include_directories(DopplersLLMPlay PRIVATE src)
# speech recognition: the processor code of whisper.cpp (third_party/whisper.cpp), built for AVX2
enable_language(C)
set(W third_party/whisper.cpp)
file(GLOB WHISPER_SRC ${W}/src/whisper.cpp ${W}/src/aneforge/*.cpp ${W}/ggml/src/*.c ${W}/ggml/src/*.cpp ${W}/ggml/src/ggml-cpu/*.c ${W}/ggml/src/ggml-cpu/*.cpp
     ${W}/ggml/src/ggml-cpu/amx/*.cpp ${W}/ggml/src/ggml-cpu/tiled/*.cpp ${W}/ggml/src/ggml-cpu/llamafile/*.cpp ${W}/ggml/src/ggml-cpu/arch/x86/*.c
     ${W}/ggml/src/ggml-cpu/arch/x86/*.cpp)
add_library(whisper STATIC ${WHISPER_SRC})
target_include_directories(whisper PUBLIC ${W}/include ${W}/ggml/include PRIVATE ${W}/src ${W}/ggml/src ${W}/ggml/src/ggml-cpu)
target_compile_definitions(whisper PRIVATE GGML_USE_CPU GGML_USE_LLAMAFILE GGML_VERSION="1.0.0" GGML_COMMIT="b5907" WHISPER_VERSION="1.9.6"
                           _GNU_SOURCE _WIN32_WINNT=0x0A00 GGML_SSE42 GGML_AVX GGML_AVX2 GGML_FMA GGML_F16C GGML_BMI2)
target_compile_options(whisper PRIVATE -O3 -w -msse4.2 -mavx -mavx2 -mfma -mf16c -mbmi2)
target_link_libraries(DopplersLLMPlay PRIVATE whisper)
target_include_directories(DopplersLLMPlay SYSTEM PRIVATE third_party/webview2/build/native/include)
target_compile_definitions(DopplersLLMPlay PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(DopplersLLMPlay PRIVATE -Wall -Wextra -Wno-unknown-pragmas -Wno-missing-field-initializers)
target_link_options(DopplersLLMPlay PRIVATE -municode -static)
target_link_libraries(DopplersLLMPlay PRIVATE normaliz ws2_32 winhttp bcrypt secur32 crypt32 ole32 shell32 user32 gdi32 uuid dwmapi dxgi pdh windowscodecs advapi32)

# the user tool that ships in DATA
add_executable(PlayUsers tools/playusers.cpp tools/playusers.rc src/core/users.cpp src/util/sys.cpp)
target_include_directories(PlayUsers PRIVATE src)
target_compile_definitions(PlayUsers PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PlayUsers PRIVATE -Wall -Wextra)
target_link_options(PlayUsers PRIVATE -municode -static)
target_link_libraries(PlayUsers PRIVATE ws2_32 bcrypt shell32)

# checks of the agent's tools: cmake --build build --target agent_test
add_executable(agent_test EXCLUDE_FROM_ALL tests/agent_test.cpp src/core/agent.cpp src/core/docs.cpp src/core/pdf.cpp src/core/books.cpp src/core/characters.cpp src/core/webact.cpp src/core/schedule.cpp src/ui/browser.cpp src/core/chats.cpp src/core/manage.cpp src/core/media.cpp src/core/webget.cpp src/core/settings.cpp src/core/images.cpp
               src/core/engine.cpp src/core/engine_strata.cpp src/core/strata.cpp src/core/qwen4.cpp src/core/inkling.cpp src/core/download.cpp src/core/gguf.cpp src/core/gpumon.cpp src/core/loras.cpp src/util/sys.cpp)
target_include_directories(agent_test PRIVATE src)
target_include_directories(agent_test SYSTEM PRIVATE third_party/webview2/build/native/include)
target_compile_definitions(agent_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(agent_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_options(agent_test PRIVATE -municode -static)
target_link_libraries(agent_test PRIVATE normaliz ws2_32 winhttp bcrypt ole32 shell32 uuid dxgi pdh windowscodecs advapi32)

# runs the STRATA engine through the app's own code, for checks and speed: cmake --build build --target strata_bench
add_executable(strata_bench EXCLUDE_FROM_ALL tests/strata_bench.cpp src/core/strata.cpp src/core/qwen4.cpp src/util/sys.cpp)
target_include_directories(strata_bench PRIVATE src)
target_compile_definitions(strata_bench PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(strata_bench PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_options(strata_bench PRIVATE -static)
target_link_libraries(strata_bench PRIVATE ws2_32 normaliz bcrypt ole32 shell32 advapi32)

# checks of the Qwen4 tokenizer, prompt and answer reading: cmake --build build --target qwen4_test
add_executable(qwen4_test EXCLUDE_FROM_ALL tests/qwen4_test.cpp src/core/qwen4.cpp src/util/sys.cpp)
target_include_directories(qwen4_test PRIVATE src)
target_compile_definitions(qwen4_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(qwen4_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_options(qwen4_test PRIVATE -static)
target_link_libraries(qwen4_test PRIVATE normaliz bcrypt ole32 shell32 advapi32)

# prints Inkling prompts as token numbers, to compare with a reference: cmake --build build --target inkling_test
add_executable(inkling_test EXCLUDE_FROM_ALL tests/inkling_test.cpp src/core/inkling.cpp src/core/qwen4.cpp src/util/sys.cpp)
target_include_directories(inkling_test PRIVATE src)
target_compile_definitions(inkling_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(inkling_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_options(inkling_test PRIVATE -static)
target_link_libraries(inkling_test PRIVATE normaliz bcrypt ole32 shell32 advapi32)

# prints what the app reads from a PDF: cmake --build build --target pdf_test
add_executable(pdf_test EXCLUDE_FROM_ALL tests/pdf_test.cpp src/core/pdf.cpp)
target_include_directories(pdf_test PRIVATE src)
target_link_options(pdf_test PRIVATE -static)
