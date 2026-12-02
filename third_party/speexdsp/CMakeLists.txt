# The upstream files retain their original licenses and formatting.
add_library(client_speexdsp STATIC
    libspeexdsp/preprocess.c
    libspeexdsp/mdf.c
    libspeexdsp/filterbank.c
    libspeexdsp/fftwrap.c
    libspeexdsp/kiss_fft.c
    libspeexdsp/kiss_fftr.c
)
target_include_directories(client_speexdsp PUBLIC include PRIVATE libspeexdsp)
target_compile_definitions(client_speexdsp PRIVATE FLOATING_POINT USE_KISS_FFT EXPORT=)
set_target_properties(client_speexdsp PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)
if(NOT WIN32)
    target_link_libraries(client_speexdsp PRIVATE m)
endif()
