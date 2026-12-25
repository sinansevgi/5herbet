# hb_ssh — one SSH session at a time to the user's machines (docs/apps/ssh.md).
# ssh_hosts.cpp is pure and host-tested; ssh.cpp drives libssh on a worker.
idf_component_register(
    SRCS "src/ssh.cpp" "src/ssh_hosts.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
    PRIV_REQUIRES hb_net libssh lwip heap freertos esp_timer log
)
