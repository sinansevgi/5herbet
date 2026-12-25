# hb_alerts — the daemon (PROJECT.md §4.3, LESSONS H43/H44): one task, a 30 s
# tick, tick hooks and flush hooks. A service: it knows nothing of entries.
idf_component_register(
    SRCS "src/alerts.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES freertos log
)
