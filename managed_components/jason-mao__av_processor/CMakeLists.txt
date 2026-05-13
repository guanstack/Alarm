set(AV_PROCESSOR_SRCS
    "src/av_pipeline_pool.c"
    "src/video_processor.c"
)

if(CONFIG_MEDIA_DUMP_ENABLE)
    list(APPEND AV_PROCESSOR_SRCS "src/media_dump.c")
endif()

if(CONFIG_AUDIO_PROCESSOR_IMPL_LIGHT)
    list(APPEND AV_PROCESSOR_SRCS "src/audio_processor_light.c")
else()
    list(APPEND AV_PROCESSOR_SRCS "src/audio_processor.c")
endif()

idf_component_register(
    SRCS ${AV_PROCESSOR_SRCS}
    INCLUDE_DIRS "include" "./"
    PRIV_INCLUDE_DIRS "private_include"
)
