target_sources(moonlight-lib PRIVATE session.c
        session_events.c
        session_worker.c
        session_priv.c
        adaptive_bitrate.c
        host_failure.c
        link_hint.c
        net_watch.c)

if (FEATURE_EMBEDDED_SHELL)
    target_sources(moonlight-lib PRIVATE embed_wrapper.c session_worker_embedded.c)
endif ()

add_subdirectory(input)
add_subdirectory(connection)
add_subdirectory(audio)
add_subdirectory(video)
