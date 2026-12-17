set(SOURCES
        main.cpp
)

add_executable(AdsLibUnitTest ${SOURCES})
target_link_libraries(AdsLibUnitTest PRIVATE AdsLib Fructose)
if (ADS_TLS)
    target_compile_definitions(AdsLibUnitTest PRIVATE BHF_ADS_TLS)
    target_link_libraries(AdsLibUnitTest PRIVATE OpenSSL::SSL)
endif ()
