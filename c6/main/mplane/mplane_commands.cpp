#include "mplane_commands.h"

#include "config.h"
#include "mplane_args.h"
#include "mplane_reply.h"
#include "mplane_req_id.h"
#include "mplane_version.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace
{
bool is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

char* trim(char* text)
{
    while (is_blank(*text))
    {
        ++text;
    }
    size_t n = strlen(text);
    while (n > 0 && is_blank(text[n - 1]))
    {
        text[--n] = '\0';
    }
    return text;
}

bool parse_args(char* text, const char* const* allowed, mplane_args* args)
{
    return args->parse(text) && args->only(allowed);
}

bool args_empty(const char* text)
{
    for (; *text != '\0'; ++text)
    {
        if (!is_blank(*text))
        {
            return false;
        }
    }
    return true;
}

const char* sdio_dir_name(sdio_test_dir d)
{
    switch (d)
    {
    case sdio_test_dir::p4c6:
        return "p4c6";
    case sdio_test_dir::c6p4:
        return "c6p4";
    default:
        return "both";
    }
}

const char* sdio_probe_name(sdio_test_probe p)
{
    switch (p)
    {
    case sdio_test_probe::internal:
        return "int";
    case sdio_test_probe::psram:
        return "psram";
    default:
        return "off";
    }
}

// P4 AXI monitor ports, by SDIO_TEST_AXI_* value (sdio_test.h).
const char* const k_axi_names[] = {nullptr, "cache", "vdma1", "vdma2", "dma2d",
                                   "h264a", "h264b", "psram", "cam",   "lcd"};
constexpr uint8_t k_axi_count = sizeof(k_axi_names) / sizeof(k_axi_names[0]);

const char* axi_name(uint8_t a)
{
    return a > 0 && a < k_axi_count ? k_axi_names[a] : "-";
}

// "off", or one or two comma-separated port names.
bool parse_axi(const char* value, uint8_t out[2])
{
    out[0] = out[1] = 0;
    if (strcasecmp(value, "off") == 0)
    {
        return true;
    }
    size_t n = 0;
    const char* p = value;
    while (*p != '\0')
    {
        const char* end = strchr(p, ',');
        const size_t len = end != nullptr ? static_cast<size_t>(end - p) : strlen(p);
        uint8_t found = 0;
        for (uint8_t a = 1; a < k_axi_count; ++a)
        {
            if (strlen(k_axi_names[a]) == len && strncasecmp(p, k_axi_names[a], len) == 0)
            {
                found = a;
            }
        }
        if (found == 0 || n == 2)
        {
            return false;
        }
        out[n++] = found;
        if (end == nullptr)
        {
            break;
        }
        p = end + 1;
        if (*p == '\0')
        {
            return false;  // trailing comma
        }
    }
    return n > 0;
}

const char* sdio_state_name(sdio_test_state s)
{
    switch (s)
    {
    case sdio_test_state::running:
        return "running";
    case sdio_test_state::done:
        return "done";
    case sdio_test_state::stopped:
        return "stopped";
    case sdio_test_state::failed:
        return "failed";
    default:
        return "idle";
    }
}

// " key=12.3" from permille, or " key=-" when unknown.
void print_permille(mplane_reply& reply, const char* key, uint16_t v)
{
    if (v == 0xffff)
    {
        reply.print(" %s=-", key);
        return;
    }
    reply.print(" %s=%u.%u", key, static_cast<unsigned>(v / 10),
                static_cast<unsigned>(v % 10));
}

void print_axi(mplane_reply& reply, const char* which, const sdio_test_window_stats& p4)
{
    reply.print("test_sdio_stat axi=%s", which);
    if (!p4.valid || (p4.axi_agent[0] == 0 && p4.axi_agent[1] == 0))
    {
        reply.write(" unavailable\n");
        return;
    }
    for (int u = 0; u < 2; ++u)
    {
        if (p4.axi_agent[u] == 0)
        {
            continue;
        }
        char key[24];
        const char* name = axi_name(p4.axi_agent[u]);
        snprintf(key, sizeof(key), "%s_rd", name);
        print_permille(reply, key, p4.axi_rd_mean_permille[u]);
        snprintf(key, sizeof(key), "%s_wr", name);
        print_permille(reply, key, p4.axi_wr_mean_permille[u]);
        snprintf(key, sizeof(key), "%s_rd_max", name);
        print_permille(reply, key, p4.axi_rd_max_permille[u]);
        snprintf(key, sizeof(key), "%s_wr_max", name);
        print_permille(reply, key, p4.axi_wr_max_permille[u]);
    }
    reply.print(" samples=%lu\n", static_cast<unsigned long>(p4.axi_samples));
}

// Memory probe in MB/s of probe CPU time (bytes per microsecond), one decimal.
void print_probe(mplane_reply& reply, const char* key, const sdio_test_window_stats& w)
{
    if (!w.valid || !w.probe_ok || w.probe_us == 0)
    {
        reply.print(" %s=-", key);
        return;
    }
    const uint64_t x10 = w.probe_bytes * 10 / w.probe_us;
    reply.print(" %s=%llu.%u", key, static_cast<unsigned long long>(x10 / 10),
                static_cast<unsigned>(x10 % 10));
}

void print_cpu(mplane_reply& reply, const char* which, const sdio_test_window_stats& c6,
               const sdio_test_window_stats& p4)
{
    reply.print("test_sdio_stat cpu=%s c6_us=%lu p4_us=%lu", which,
                static_cast<unsigned long>(c6.window_us),
                static_cast<unsigned long>(p4.window_us));
    print_permille(reply, "c6", c6.valid ? c6.busy_permille[0] : 0xffff);
    for (uint8_t c = 0; c < 2; ++c)
    {
        char key[8];
        snprintf(key, sizeof(key), "p4c%u", static_cast<unsigned>(c));
        print_permille(reply, key,
                       p4.valid && c < p4.cores ? p4.busy_permille[c] : 0xffff);
    }
    reply.write("\n");
}

void print_flow(mplane_reply& reply, const char* name, const sdio_test_flow& f)
{
    if (!f.ran)
    {
        return;
    }
    const uint64_t kbps = f.rx_us ? f.rx_bytes * 8000 / f.rx_us : 0;
    reply.print("test_sdio_stat flow=%s sent=%lu send_fail=%lu tx_us=%lu rx=%lu lost=%lu "
                "reorder=%lu bad=%lu rx_us=%lu rx_bytes=%llu kbps=%llu\n",
                name, static_cast<unsigned long>(f.sent),
                static_cast<unsigned long>(f.send_fail),
                static_cast<unsigned long>(f.sender_us), static_cast<unsigned long>(f.rx),
                static_cast<unsigned long>(f.lost), static_cast<unsigned long>(f.reorder),
                static_cast<unsigned long>(f.bad), static_cast<unsigned long>(f.rx_us),
                static_cast<unsigned long long>(f.rx_bytes),
                static_cast<unsigned long long>(kbps));
}

const char* bool_name(bool v)
{
    return v ? "true" : "false";
}

// Parses an `addrN=` value: "" leaves the filter disabled.
bool parse_mac_filter(const char* value, mac_filter* out)
{
    *out = mac_filter{};
    if (value == nullptr || *value == '\0')
    {
        return true;
    }
    if (!mplane_parse_mac(value, out->addr))
    {
        return false;
    }
    out->enabled = true;
    return true;
}

bool parse_optional_mac(const char* value, std::optional<mac_address>* out)
{
    out->reset();
    if (value == nullptr || *value == '\0')
    {
        return true;
    }
    mac_address mac{};
    if (!mplane_parse_mac(value, mac.data()))
    {
        return false;
    }
    *out = mac;
    return true;
}
}  // namespace

const mplane_commands::command mplane_commands::k_commands[] = {
    {"help", "?", "", needs::device, &mplane_commands::cmd_help},
    {"ping", "p", "", needs::device, &mplane_commands::cmd_ping},
    {"version", "ver", "", needs::device, &mplane_commands::cmd_version},
    {"reset", "r", "[mode=WINJECT|OTA]", needs::device,
     &mplane_commands::cmd_reset},
    {"save", nullptr, "<slot 0-9>  (network, radio, rx filter, tune)",
     needs::device, &mplane_commands::cmd_save},
    {"load", nullptr, "<slot 0-9>", needs::device, &mplane_commands::cmd_load},
    {"network", "sn",
     "ip=<a.b.c.d>/<prefix> type=<dhcp|static> timeout=<s>", needs::device,
     &mplane_commands::cmd_network},
    {"tune_param", "tp", "set_eth_dma_burst_len=<1|2|4|8|16|32>",
     needs::device, &mplane_commands::cmd_tune_param},
    {"tune_tx_param", "ttp",
     "eth_rx_ring_sz=<u8> tx_queue_sz=<u8> wifi_tx_ring_sz=<u8>",
     needs::device, &mplane_commands::cmd_tune_tx_param},
    {"tune_rx_param", "trp",
     "eth_tx_ring_sz=<u8> rx_queue_sz=<u8> wifi_rx_ring_sz=<u8>",
     needs::device, &mplane_commands::cmd_tune_rx_param},
    {"tx_info", "ti", "", needs::radio, &mplane_commands::cmd_tx_info},
    {"rx_info", "ri", "", needs::radio, &mplane_commands::cmd_rx_info},
    {"radio_tx", "rt",
     "channel=<u8> tx_power=<dBm> modulation=<name> cca=<bool>", needs::radio,
     &mplane_commands::cmd_radio_tx},
    {"radio_tx_info", "rti", "", needs::radio,
     &mplane_commands::cmd_radio_tx_info},
    {"radio_tx_cal", "rtc",
     "group=<name> points=<drv:dBm,...> | group=<name> scale=<dB/dB> offset=<dBm> | "
     "[group=<name>] reset=true",
     needs::radio,
     &mplane_commands::cmd_radio_tx_cal},
    {"radio_tx_edca", "rte",
     "aifsn=<2-15> cwmin=<3|7|15|...|1023> cca_reg=<0|1> | reset=true  "
     "(aifsn, cwmin: saved on the board)",
     needs::radio, &mplane_commands::cmd_radio_tx_edca},
    {"radio_caps_info", "rci", "", needs::radio,
     &mplane_commands::cmd_radio_caps_info},
    {"rx_filter_addr3", "rf3", "addr=<mac|empty>", needs::radio,
     &mplane_commands::cmd_rx_filter_addr3},
    {"test_ether_rx", "ter", "port=<port|0>", needs::test,
     &mplane_commands::cmd_test_ether_rx},
    {"test_ether_tx", "tet",
     "id=<u8> host=<ip> port=<port> mtu=<u16> count=<u16|0> rate=<kbps>",
     needs::test, &mplane_commands::cmd_test_ether_tx},
    {"test_ether_rx_stat", "ters", "clear=<bool>", needs::test,
     &mplane_commands::cmd_test_ether_rx_stat},
    {"test_wifi_rx", "twr", "addr1=<mac> addr2=<mac> addr3=<mac>  (none: stop)",
     needs::test, &mplane_commands::cmd_test_wifi_rx},
    {"test_wifi_tx", "twt",
     "[id=<u8>] addr1=<mac> addr2=<mac> addr3=<mac> mtu=<u16> count=<u16|0> "
     "rate=<kbps>",
     needs::test, &mplane_commands::cmd_test_wifi_tx},
    {"test_wifi_rx_stat", "twrs", "clear=<bool>", needs::test,
     &mplane_commands::cmd_test_wifi_rx_stat},
    {"test_tx_drop", "ttd",
     "burst_size_low=<1-1000> burst_size_high=<1-1000> fixed_drop_rate=<pkt/s> "
     "max_rate=<pkt/s>  (no rate: off; not saved)",
     needs::test, &mplane_commands::cmd_test_tx_drop},
    {"test_tx_drop_stat", "ttds", "clear=<bool>", needs::test,
     &mplane_commands::cmd_test_tx_drop_stat},
    {"test_sdio", "tsd",
     "dir=<p4c6|c6p4|both> mtu=<8-1504> count=<0-1000000> [pacing_us=<0-1000000>, count*pacing_us <= 1 h] "
     "[probe=<off|int|psram>] [base_ms=<0-10000>] [axi=<off|port[,port]>]  (count=0: stop; "
     "axi ports: cache vdma1 vdma2 dma2d h264a h264b psram cam lcd, default cache,psram, "
     "P4 rev 3.0+ only)",
     needs::test, &mplane_commands::cmd_test_sdio},
    {"test_sdio_stat", "tsds", "", needs::test, &mplane_commands::cmd_test_sdio_stat},
};

mplane_commands::mplane_commands(mplane_device_backend& device,
                                 mplane_radio_backend* radio,
                                 mplane_test_backend* test)
    : device_(device), radio_(radio), test_(test)
{
}

void mplane_commands::handle_text(char* text, mplane_reply& reply)
{
    if (text == nullptr)
    {
        return;
    }
    char* line = text;
    while (line != nullptr)
    {
        char* next = strchr(line, '\n');
        if (next != nullptr)
        {
            *next++ = '\0';
        }
        handle_line(line, reply);
        line = next;
    }
}

void mplane_commands::handle_line(char* line, mplane_reply& reply)
{
    if (line == nullptr)
    {
        return;
    }
    char* text = trim(line);
    if (*text == '\0' || *text == '#')
    {
        return;
    }
    uint8_t req_id = 0;
    bool have_req_id = false;
    if (!mplane_peel_cmd_prefix(&text, &req_id, &have_req_id))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    char* args = text;
    while (*args != '\0' && !is_blank(*args))
    {
        ++args;
    }
    if (*args != '\0')
    {
        *args++ = '\0';
    }
    mplane_req_id_reply req_reply(reply, req_id);
    mplane_reply& out = have_req_id ? static_cast<mplane_reply&>(req_reply)
                                    : reply;

    for (const command& cmd : k_commands)
    {
        if (strcasecmp(text, cmd.name) != 0 &&
            (cmd.alias == nullptr || strcasecmp(text, cmd.alias) != 0))
        {
            continue;
        }
        if ((cmd.backend == needs::radio && radio_ == nullptr) ||
            (cmd.backend == needs::test && test_ == nullptr))
        {
            out.nok(mplane_status::no_device);
            return;
        }
        (this->*cmd.fn)(args, out);
        return;
    }
    out.nok("ENOSYS");
}

void mplane_commands::cmd_help(char* args, mplane_reply& reply)
{
    (void)args;
    for (const command& cmd : k_commands)
    {
        if (cmd.alias != nullptr)
        {
            reply.print("%s|%s %s\n", cmd.name, cmd.alias, cmd.usage);
        }
        else
        {
            reply.print("%s %s\n", cmd.name, cmd.usage);
        }
    }
    if (radio_ != nullptr)
    {
        reply.write("modulations: ");
        reply.write(radio_->modulation_list());
        reply.write("\n");
    }
}

void mplane_commands::cmd_ping(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    reply.write("pong\n");
}

void mplane_commands::cmd_version(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    const char* ver = device_.version();
    uint8_t major = 0;
    uint8_t minor = 0;
    uint16_t patch = 0;
    if (!mplane_parse_version(ver, &major, &minor, &patch))
    {
        reply.nok(mplane_status::io_error);
        return;
    }
    // Frozen across protocol versions: docs/mplane.md § Version discovery.
    reply.print("OK version ver=%s proto=%u.%u\n", ver, major, minor);
}

void mplane_commands::cmd_reset(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"mode", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    std::optional<WinjectMode> mode;
    const char* value = kv.find("mode");
    if (value != nullptr)
    {
        if (strcasecmp(value, "WINJECT") == 0)
        {
            mode = WINJECT_MODE_STANDALONE;
        }
        else if (strcasecmp(value, "OTA") == 0)
        {
            mode = WINJECT_MODE_OTA;
        }
        else
        {
            reply.nok(mplane_status::invalid);
            return;
        }
    }
    const mplane_status st = device_.restart(mode);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::handle_slot(char* args, bool save, mplane_reply& reply)
{
    unsigned long slot = 0;
    if (!mplane_parse_uint(trim(args), 0, SETTINGS_SLOT_COUNT - 1, &slot))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    const uint8_t s = static_cast<uint8_t>(slot);
    const mplane_status st = save ? device_.save(s) : device_.load(s);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::cmd_save(char* args, mplane_reply& reply)
{
    handle_slot(args, true, reply);
}

void mplane_commands::cmd_load(char* args, mplane_reply& reply)
{
    handle_slot(args, false, reply);
}

void mplane_commands::cmd_network(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"ip", "type", "timeout", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    network_config cfg = device_.network();
    if (!kv.empty())
    {
        const char* ip = kv.find("ip");
        if (ip != nullptr)
        {
            bool has_prefix = false;
            if (!mplane_parse_ipv4_prefix(ip, &cfg.ip, &cfg.prefix,
                                          &has_prefix))
            {
                reply.nok(mplane_status::invalid);
                return;
            }
        }
        const char* type = kv.find("type");
        if (type != nullptr)
        {
            if (strcasecmp(type, "dhcp") == 0)
            {
                cfg.type = network_type::dhcp;
            }
            else if (strcasecmp(type, "static") == 0)
            {
                cfg.type = network_type::static_ip;
            }
            else
            {
                reply.nok(mplane_status::invalid);
                return;
            }
        }
        unsigned long timeout = 0;
        const mplane_args::status ts = kv.get_uint("timeout", 0, 65535, &timeout);
        if (ts == mplane_args::status::invalid)
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (ts == mplane_args::status::ok)
        {
            cfg.timeout_s = static_cast<uint16_t>(timeout);
        }
        if (!network_config_valid(cfg))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        const mplane_status st = device_.set_network(cfg);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
        cfg = device_.network();
    }
    char ip_str[16];
    mplane_format_ipv4(cfg.ip, ip_str, sizeof(ip_str));
    reply.print("OK network ip=%s/%u type=%s timeout=%u\n", ip_str,
                static_cast<unsigned>(cfg.prefix),
                cfg.type == network_type::dhcp ? "dhcp" : "static",
                static_cast<unsigned>(cfg.timeout_s));
}

void mplane_commands::handle_tune(char* args, const char* name,
                                  const tune_field* fields, size_t field_count,
                                  mplane_reply& reply)
{
    static constexpr size_t k_max_fields = 3;
    const char* keys[k_max_fields + 1] = {};
    for (size_t i = 0; i < field_count && i < k_max_fields; ++i)
    {
        keys[i] = fields[i].key;
    }
    mplane_args kv;
    if (field_count > k_max_fields || !parse_args(args, keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    tune_config cfg = device_.tune();
    if (!kv.empty())
    {
        for (size_t i = 0; i < field_count; ++i)
        {
            unsigned long v = 0;
            const mplane_args::status s = kv.get_uint(fields[i].key, 0, 255, &v);
            if (s == mplane_args::status::invalid)
            {
                reply.nok(mplane_status::invalid);
                return;
            }
            if (s == mplane_args::status::ok)
            {
                cfg.*(fields[i].member) = static_cast<uint8_t>(v);
            }
        }
        const mplane_status st = device_.set_tune(cfg);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
        cfg = device_.tune();
    }
    reply.print("OK %s", name);
    for (size_t i = 0; i < field_count; ++i)
    {
        reply.print(" %s=%u", fields[i].key,
                    static_cast<unsigned>(cfg.*(fields[i].member)));
    }
    reply.write("\n");
}

void mplane_commands::cmd_tune_param(char* args, mplane_reply& reply)
{
    static const tune_field k_fields[] = {
        {"set_eth_dma_burst_len", &tune_config::eth_dma_burst_len},
    };
    handle_tune(args, "tune_param", k_fields, 1, reply);
}

void mplane_commands::cmd_tune_tx_param(char* args, mplane_reply& reply)
{
    static const tune_field k_fields[] = {
        {"eth_rx_ring_sz", &tune_config::eth_rx_ring_sz},
        {"tx_queue_sz", &tune_config::tx_queue_sz},
        {"wifi_tx_ring_sz", &tune_config::wifi_tx_ring_sz},
    };
    handle_tune(args, "tune_tx_param", k_fields, 3, reply);
}

void mplane_commands::cmd_tune_rx_param(char* args, mplane_reply& reply)
{
    static const tune_field k_fields[] = {
        {"eth_tx_ring_sz", &tune_config::eth_tx_ring_sz},
        {"rx_queue_sz", &tune_config::rx_queue_sz},
        {"wifi_rx_ring_sz", &tune_config::wifi_rx_ring_sz},
    };
    handle_tune(args, "tune_rx_param", k_fields, 3, reply);
}

void mplane_commands::cmd_tx_info(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    reply.print(
        "tx_info tx_queue_sz=%u in_flight=%u dropped_invalid_frame=%lu "
        "dropped_tx_queue=%lu dropped_wifi=%lu ether_pkt=%lu air_pkt=%lu "
        "ts=%llu\n",
        static_cast<unsigned>(radio_->tx_queue_size()),
        static_cast<unsigned>(radio_->tx_in_flight()),
        static_cast<unsigned long>(radio_->tx_dropped_invalid_frame()),
        static_cast<unsigned long>(radio_->tx_dropped_tx_queue()),
        static_cast<unsigned long>(radio_->tx_dropped_wifi()),
        static_cast<unsigned long>(radio_->tx_ether_pkt()),
        static_cast<unsigned long>(radio_->tx_air_pkt()),
        static_cast<unsigned long long>(device_.uptime_us()));
}

void mplane_commands::cmd_rx_info(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    reply.print(
        "rx_info rx_queue_sz=%u dropped_filter_mismatched=%lu "
        "dropped_rx_queue=%lu dropped_no_peer=%lu dropped_send_failed=%lu "
        "ether_pkt=%lu air_pkt=%lu ts=%llu\n",
        static_cast<unsigned>(radio_->rx_queue_size()),
        static_cast<unsigned long>(radio_->rx_dropped_filter_mismatched()),
        static_cast<unsigned long>(radio_->rx_dropped_rx_queue()),
        static_cast<unsigned long>(radio_->rx_dropped_no_peer()),
        static_cast<unsigned long>(radio_->rx_dropped_send_failed()),
        static_cast<unsigned long>(radio_->rx_ether_pkt()),
        static_cast<unsigned long>(radio_->rx_air_pkt()),
        static_cast<unsigned long long>(device_.uptime_us()));
}

void mplane_commands::print_radio(const char* prefix, const radio_config& cfg,
                                  mplane_reply& reply) const
{
    int8_t applied = 0;
    if (radio_ != nullptr && radio_->tx_power_applied_dbm(&applied))
    {
        reply.print("%sradio_tx channel=%u tx_power=%d modulation=%s cca=%s "
                    "tx_power_applied=%d\n",
                    prefix, static_cast<unsigned>(cfg.channel),
                    static_cast<int>(cfg.tx_power_dbm), cfg.modulation,
                    bool_name(cfg.cca_enabled), static_cast<int>(applied));
        return;
    }
    reply.print("%sradio_tx channel=%u tx_power=%d modulation=%s cca=%s\n",
                prefix, static_cast<unsigned>(cfg.channel),
                static_cast<int>(cfg.tx_power_dbm), cfg.modulation,
                bool_name(cfg.cca_enabled));
}

void mplane_commands::cmd_radio_tx(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"channel", "tx_power", "modulation",
                                         "cca", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (!kv.empty())
    {
        radio_patch patch;
        unsigned long channel = 0;
        long power = 0;
        bool cca = false;
        const mplane_args::status cs =
            kv.get_uint("channel", WIFI_CHANNEL_MIN, WIFI_CHANNEL_MAX, &channel);
        const mplane_args::status ps = kv.get_int(
            "tx_power", WIFI_TX_POWER_DBM_MIN, WIFI_TX_POWER_DBM_MAX, &power);
        const mplane_args::status bs = kv.get_bool("cca", &cca);
        const char* modulation = kv.find("modulation");
        if (cs == mplane_args::status::invalid ||
            ps == mplane_args::status::invalid ||
            bs == mplane_args::status::invalid ||
            (modulation != nullptr &&
             (*modulation == '\0' ||
              strlen(modulation) >= SETTINGS_MODULATION_MAX)))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (cs == mplane_args::status::ok)
        {
            patch.channel = static_cast<uint8_t>(channel);
        }
        if (ps == mplane_args::status::ok)
        {
            patch.tx_power_dbm = static_cast<int8_t>(power);
        }
        if (bs == mplane_args::status::ok)
        {
            patch.cca_enabled = cca;
        }
        patch.modulation = modulation;
        const mplane_status st = radio_->set_radio(patch);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
    }
    print_radio("OK ", radio_->radio(), reply);
}

// "-29.30" style text for a fixed-point value.
static void format_fixed(long v, unsigned decimals, char* out, size_t n)
{
    long scale = 1;
    for (unsigned i = 0; i < decimals; i++)
    {
        scale *= 10;
    }
    const unsigned long a = static_cast<unsigned long>(v < 0 ? -v : v);
    snprintf(out, n, "%s%lu.%0*lu", v < 0 ? "-" : "", a / scale, static_cast<int>(decimals),
             a % scale);
}

// "8:-29.30,66:2.60,72:9.50": drv:dBm pairs (dBm up to 2 decimals).
static bool parse_cal_points(char* text, radio_tx_cal_curve* out)
{
    out->n = 0;
    char* save = nullptr;
    for (char* tok = strtok_r(text, ",", &save); tok != nullptr;
         tok = strtok_r(nullptr, ",", &save))
    {
        char* colon = strchr(tok, ':');
        if (colon == nullptr || out->n >= k_radio_tx_cal_points_max)
        {
            return false;
        }
        *colon = '\0';
        unsigned long drv = 0;
        long dbm = 0;
        if (!mplane_parse_uint(tok, 0, 255, &drv) ||
            !mplane_parse_fixed(colon + 1, 2, -9999, 9999, &dbm))
        {
            return false;
        }
        out->p[out->n].drv = static_cast<uint8_t>(drv);
        out->p[out->n].dbm_x100 = static_cast<int16_t>(dbm);
        out->n++;
    }
    return out->n > 0;
}

void mplane_commands::cmd_radio_tx_cal(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"group", "points", "scale", "offset", "reset",
                                         nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (!kv.empty())
    {
        radio_tx_cal_patch patch;
        patch.group = kv.find("group");
        char* points = const_cast<char*>(kv.find("points"));
        long scale = 0;
        long offset = 0;
        const mplane_args::status ss = kv.get_fixed("scale", 3, 1, 99999, &scale);
        const mplane_args::status os = kv.get_fixed("offset", 2, -99999, 99999, &offset);
        const mplane_args::status rs = kv.get_bool("reset", &patch.reset);
        const bool line = ss == mplane_args::status::ok && os == mplane_args::status::ok;
        const bool half_line = (ss == mplane_args::status::absent) !=
                               (os == mplane_args::status::absent);
        // Exactly one of: reset, points, scale+offset; a curve needs a group.
        const int forms = (patch.reset ? 1 : 0) + (points != nullptr ? 1 : 0) + (line ? 1 : 0);
        if (ss == mplane_args::status::invalid || os == mplane_args::status::invalid ||
            rs == mplane_args::status::invalid || half_line || forms != 1 ||
            (!patch.reset && patch.group == nullptr) ||
            (patch.group != nullptr && *patch.group == '\0'))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (points != nullptr && !parse_cal_points(points, &patch.curve))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (line)
        {
            // out = scale * (drv / 4) + offset, over the driver range 8..88.
            patch.curve.n = 2;
            patch.curve.p[0].drv = 8;
            patch.curve.p[0].dbm_x100 = static_cast<int16_t>(offset + 8 * scale / 40);
            patch.curve.p[1].drv = 88;
            patch.curve.p[1].dbm_x100 = static_cast<int16_t>(offset + 88 * scale / 40);
        }
        const mplane_status st = radio_->set_tx_cal(patch);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
    }
    const size_t groups = radio_->tx_cal_groups();
    if (groups == 0)
    {
        reply.nok(mplane_status::unsupported);
        return;
    }
    for (size_t g = 0; g < groups; g++)
    {
        radio_tx_cal_curve c;
        const mplane_status st = radio_->tx_cal(g, &c);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
        char pts[k_radio_tx_cal_points_max * 12 + 1] = "";
        size_t len = 0;
        for (size_t i = 0; i < c.n && len < sizeof(pts); i++)
        {
            char dbm[16];
            format_fixed(c.p[i].dbm_x100, 2, dbm, sizeof(dbm));
            len += snprintf(pts + len, sizeof(pts) - len, "%s%u:%s", i ? "," : "",
                            static_cast<unsigned>(c.p[i].drv), dbm);
        }
        reply.print("%sradio_tx_cal group=%s default=%s points=%s\n", g == 0 ? "OK " : "",
                    c.group, bool_name(c.is_default), pts);
    }
    print_radio("", radio_->radio(), reply);
}

void mplane_commands::cmd_radio_tx_edca(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"aifsn", "cwmin", "cca_reg", "reset", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (!kv.empty())
    {
        unsigned long aifsn = 0;
        unsigned long cwmin = 0;
        unsigned long cca_reg = 0;
        const mplane_args::status as =
            kv.get_uint("aifsn", k_edca_aifsn_min, k_edca_aifsn_max, &aifsn);
        const mplane_args::status cs =
            kv.get_uint("cwmin", k_edca_cwmin_min, k_edca_cwmin_max, &cwmin);
        const mplane_args::status rs = kv.get_uint("cca_reg", 0, 1, &cca_reg);
        radio_tx_edca_patch patch;
        const mplane_args::status zs = kv.get_bool("reset", &patch.reset);
        const bool any = as == mplane_args::status::ok || cs == mplane_args::status::ok ||
                         rs == mplane_args::status::ok;
        if (as == mplane_args::status::invalid || cs == mplane_args::status::invalid ||
            rs == mplane_args::status::invalid || zs == mplane_args::status::invalid ||
            patch.reset == any ||  // exactly one of: reset, values
            (cs == mplane_args::status::ok && (cwmin & (cwmin + 1)) != 0))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (as == mplane_args::status::ok)
        {
            patch.aifsn = static_cast<uint8_t>(aifsn);
        }
        if (cs == mplane_args::status::ok)
        {
            patch.cwmin = static_cast<uint16_t>(cwmin);
        }
        if (rs == mplane_args::status::ok)
        {
            patch.cca_reg = static_cast<uint8_t>(cca_reg);
        }
        const mplane_status st = radio_->set_tx_edca(patch);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
    }
    radio_tx_edca e;
    const mplane_status st = radio_->tx_edca(&e);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.print("OK radio_tx_edca aifsn=%u cwmin=%u cca_reg=%u cca_reg_now=%u\n",
                static_cast<unsigned>(e.aifsn), static_cast<unsigned>(e.cwmin),
                static_cast<unsigned>(e.cca_reg),
                static_cast<unsigned>(e.cca_reg_now));
}

void mplane_commands::cmd_radio_tx_info(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    print_radio("", radio_->radio(), reply);
    int8_t rssi = 0;
    if (radio_->rx_rssi(&rssi))
    {
        reply.print("radio_rx rssi=%d\n", static_cast<int>(rssi));
    }
    int16_t temp = 0;
    if (radio_->temperature_c_x10(&temp))
    {
        char t[16];
        format_fixed(temp, 1, t, sizeof(t));
        reply.print("radio_temp c=%s\n", t);
    }
}

namespace
{
const char* fcs_mode_name(fcs_mode mode)
{
    switch (mode)
    {
    case fcs_mode::signal:
        return "SIGNAL";
    case fcs_mode::actual:
        return "ACTUAL";
    }
    return "ACTUAL";
}
}  // namespace

void mplane_commands::cmd_radio_caps_info(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    reply.print("OK radio_caps_info fcs=%s\n",
                fcs_mode_name(radio_->caps().fcs));
}

void mplane_commands::cmd_rx_filter_addr3(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"addr", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (!kv.empty())
    {
        mac_filter filter;
        if (!parse_mac_filter(kv.find("addr"), &filter))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        const mplane_status st = radio_->set_rx_filter_addr3(filter);
        if (st != mplane_status::ok)
        {
            reply.nok(st);
            return;
        }
    }
    const mac_filter cur = radio_->rx_filter_addr3();
    char mac[18] = "";
    if (cur.enabled)
    {
        mplane_format_mac(cur.addr, mac, sizeof(mac));
    }
    reply.print("OK rx_filter_addr3 addr=%s\n", mac);
}

void mplane_commands::cmd_test_ether_rx(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"port", nullptr};
    mplane_args kv;
    unsigned long port = 0;
    if (!parse_args(args, k_keys, &kv) ||
        kv.get_uint("port", 0, 65535, &port) != mplane_args::status::ok)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    const mplane_status st =
        test_->set_ether_rx_port(static_cast<uint16_t>(port));
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.print("OK ether_rx port=%lu\n", port);
}

void mplane_commands::cmd_test_ether_tx(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"id",  "host",  "port", "mtu",
                                         "count", "rate", nullptr};
    mplane_args kv;
    unsigned long id = 0;
    unsigned long count = 0;
    if (!parse_args(args, k_keys, &kv) ||
        kv.get_uint("id", 0, 255, &id) != mplane_args::status::ok ||
        kv.get_uint("count", 0, 65535, &count) != mplane_args::status::ok)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    ether_tx_request req;
    req.id = static_cast<uint8_t>(id);
    req.count = static_cast<uint16_t>(count);
    if (count != 0)
    {
        unsigned long port = 0;
        unsigned long mtu = 0;
        unsigned long rate = 0;
        if (!mplane_parse_ipv4(kv.find("host"), &req.host) ||
            kv.get_uint("port", 1, 65535, &port) != mplane_args::status::ok ||
            kv.get_uint("mtu", 1, ETHER_TEST_MTU_MAX, &mtu) !=
                mplane_args::status::ok ||
            kv.get_uint("rate", 0, 1000000, &rate) ==
                mplane_args::status::invalid)
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        req.port = static_cast<uint16_t>(port);
        req.mtu = static_cast<uint16_t>(mtu);
        req.rate_kbps = static_cast<uint32_t>(rate);
    }
    const mplane_status st = test_->ether_tx(req);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

bool mplane_commands::parse_clear(char* args, bool* clear)
{
    static const char* const k_keys[] = {"clear", nullptr};
    mplane_args kv;
    *clear = false;
    return parse_args(args, k_keys, &kv) &&
           kv.get_bool("clear", clear) != mplane_args::status::invalid;
}

void mplane_commands::print_stats(const char* name, const rx_test_stats& stats,
                                  bool with_fec, mplane_reply& reply)
{
    reply.print("%s pkt=%llu byt=%llu", name,
                static_cast<unsigned long long>(stats.pkt),
                static_cast<unsigned long long>(stats.byt));
    if (with_fec)
    {
        reply.print(" fec_error_pkt=%llu",
                    static_cast<unsigned long long>(stats.fec_error_pkt));
    }
    reply.write("\n");
}

void mplane_commands::cmd_test_ether_rx_stat(char* args, mplane_reply& reply)
{
    bool clear = false;
    if (!parse_clear(args, &clear))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    print_stats("test_ether_rx_stat", test_->ether_rx_stats(clear), false,
                reply);
}

void mplane_commands::cmd_test_wifi_rx(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"addr1", "addr2", "addr3", nullptr};
    mplane_args kv;
    wifi_rx_match match;
    if (!parse_args(args, k_keys, &kv) ||
        !parse_mac_filter(kv.find("addr1"), &match.addr1) ||
        !parse_mac_filter(kv.find("addr2"), &match.addr2) ||
        !parse_mac_filter(kv.find("addr3"), &match.addr3))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    const mplane_status st = test_->set_wifi_rx_match(match);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::cmd_test_wifi_tx(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"id",  "addr1", "addr2", "addr3",
                                         "mtu", "count", "rate",  nullptr};
    mplane_args kv;
    unsigned long count = 0;
    if (!parse_args(args, k_keys, &kv) ||
        kv.get_uint("count", 0, 65535, &count) != mplane_args::status::ok)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    wifi_tx_request req;
    req.count = static_cast<uint16_t>(count);
    unsigned long id = 0;
    const mplane_args::status ids = kv.get_uint("id", 0, 255, &id);
    if (ids == mplane_args::status::invalid)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (ids == mplane_args::status::ok)
    {
        req.id = static_cast<uint8_t>(id);
    }
    if (count != 0)
    {
        unsigned long mtu = 0;
        unsigned long rate = 0;
        if (kv.get_uint("mtu", WIFI_RADIO_INJECT_MIN, WIFI_RADIO_INJECT_MAX,
                        &mtu) != mplane_args::status::ok ||
            kv.get_uint("rate", 0, 1000000, &rate) ==
                mplane_args::status::invalid ||
            !parse_optional_mac(kv.find("addr1"), &req.addr1) ||
            !parse_optional_mac(kv.find("addr2"), &req.addr2) ||
            !parse_optional_mac(kv.find("addr3"), &req.addr3))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        req.mtu = static_cast<uint16_t>(mtu);
        req.rate_kbps = static_cast<uint32_t>(rate);
    }
    const mplane_status st = test_->wifi_tx(req);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::cmd_test_wifi_rx_stat(char* args, mplane_reply& reply)
{
    bool clear = false;
    if (!parse_clear(args, &clear))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    print_stats("test_wifi_rx_stat", test_->wifi_rx_stats(clear), true, reply);
}

void mplane_commands::cmd_test_tx_drop(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"burst_size_low", "burst_size_high",
                                         "fixed_drop_rate", "max_rate", nullptr};
    mplane_args kv;
    if (!parse_args(args, k_keys, &kv))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    unsigned long low = 1;
    unsigned long high = 0;
    unsigned long fixed = 0;
    unsigned long max = 0;
    const mplane_args::status highs =
        kv.get_uint("burst_size_high", 1, k_tx_drop_burst_max, &high);
    if (kv.get_uint("burst_size_low", 1, k_tx_drop_burst_max, &low) ==
            mplane_args::status::invalid ||
        highs == mplane_args::status::invalid ||
        kv.get_uint("fixed_drop_rate", 0, k_tx_drop_rate_max, &fixed) ==
            mplane_args::status::invalid ||
        kv.get_uint("max_rate", 0, k_tx_drop_rate_max, &max) ==
            mplane_args::status::invalid)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    if (highs == mplane_args::status::absent)
    {
        high = low;
    }
    // Burst sizes without a rate would silently switch the dropper off.
    if (high < low || (fixed == 0 && max == 0 && !kv.empty()
                       && (kv.find("burst_size_low") != nullptr ||
                           kv.find("burst_size_high") != nullptr)))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    tx_drop_config cfg;
    cfg.burst_low = static_cast<uint32_t>(low);
    cfg.burst_high = static_cast<uint32_t>(high);
    cfg.fixed_rate = static_cast<uint32_t>(fixed);
    cfg.max_rate = static_cast<uint32_t>(max);
    const mplane_status st = test_->set_tx_drop(cfg);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::cmd_test_tx_drop_stat(char* args, mplane_reply& reply)
{
    bool clear = false;
    if (!parse_clear(args, &clear))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    tx_drop_config cfg;
    tx_drop_stats s;
    const mplane_status st = test_->tx_drop_stat(clear, &cfg, &s);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.print("test_tx_drop_stat burst_size_low=%lu burst_size_high=%lu "
                "fixed_drop_rate=%lu max_rate=%lu passed=%llu dropped_fixed=%llu "
                "dropped_rate=%llu bursts=%llu\n",
                static_cast<unsigned long>(cfg.burst_low),
                static_cast<unsigned long>(cfg.burst_high),
                static_cast<unsigned long>(cfg.fixed_rate),
                static_cast<unsigned long>(cfg.max_rate),
                static_cast<unsigned long long>(s.passed),
                static_cast<unsigned long long>(s.dropped_fixed),
                static_cast<unsigned long long>(s.dropped_rate),
                static_cast<unsigned long long>(s.bursts));
}

constexpr uint64_t k_sdio_test_max_paced_us = 3600ull * 1000000ull;

void mplane_commands::cmd_test_sdio(char* args, mplane_reply& reply)
{
    static const char* const k_keys[] = {"dir",   "mtu",     "count", "pacing_us",
                                         "probe", "base_ms", "axi",   nullptr};
    mplane_args kv;
    unsigned long count = 0;
    if (!parse_args(args, k_keys, &kv) ||
        kv.get_uint("count", 0, 1000000, &count) != mplane_args::status::ok)
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    sdio_test_request req;
    req.count = static_cast<uint32_t>(count);
    if (count != 0)
    {
        unsigned long mtu = 0;
        unsigned long pacing = 0;
        unsigned long base = req.base_ms;
        const char* dir = kv.find("dir");
        const char* probe = kv.find("probe");
        if (kv.get_uint("mtu", 8, 1504, &mtu) != mplane_args::status::ok ||
            kv.get_uint("pacing_us", 0, 1000000, &pacing) == mplane_args::status::invalid ||
            kv.get_uint("base_ms", 0, 10000, &base) == mplane_args::status::invalid ||
            dir == nullptr ||
            // Microsecond counters are 32-bit: keep a paced run under an hour.
            static_cast<uint64_t>(count) * pacing > k_sdio_test_max_paced_us)
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (strcasecmp(dir, "p4c6") == 0)
        {
            req.dir = sdio_test_dir::p4c6;
        }
        else if (strcasecmp(dir, "c6p4") == 0)
        {
            req.dir = sdio_test_dir::c6p4;
        }
        else if (strcasecmp(dir, "both") == 0)
        {
            req.dir = sdio_test_dir::both;
        }
        else
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        if (probe == nullptr || strcasecmp(probe, "off") == 0)
        {
            req.probe = sdio_test_probe::off;
        }
        else if (strcasecmp(probe, "int") == 0)
        {
            req.probe = sdio_test_probe::internal;
        }
        else if (strcasecmp(probe, "psram") == 0)
        {
            req.probe = sdio_test_probe::psram;
        }
        else
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        const char* axi = kv.find("axi");
        if (axi != nullptr && !parse_axi(axi, req.axi_agent))
        {
            reply.nok(mplane_status::invalid);
            return;
        }
        req.mtu = static_cast<uint16_t>(mtu);
        req.pacing_us = static_cast<uint32_t>(pacing);
        req.base_ms = static_cast<uint32_t>(base);
    }
    const mplane_status st = test_->sdio_test(req);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.ok();
}

void mplane_commands::cmd_test_sdio_stat(char* args, mplane_reply& reply)
{
    if (!args_empty(args))
    {
        reply.nok(mplane_status::invalid);
        return;
    }
    sdio_test_result r;
    const mplane_status st = test_->sdio_test_stat(&r);
    if (st != mplane_status::ok)
    {
        reply.nok(st);
        return;
    }
    reply.print("test_sdio_stat state=%s", sdio_state_name(r.state));
    if (r.state == sdio_test_state::idle)
    {
        reply.write("\n");
        return;
    }
    if (r.error != nullptr)
    {
        reply.print(" error=%s", r.error);
    }
    reply.print(" run=%u dir=%s mtu=%u count=%lu pacing_us=%lu probe=%s base_ms=%lu",
                static_cast<unsigned>(r.run), sdio_dir_name(r.req.dir),
                static_cast<unsigned>(r.req.mtu), static_cast<unsigned long>(r.req.count),
                static_cast<unsigned long>(r.req.pacing_us), sdio_probe_name(r.req.probe),
                static_cast<unsigned long>(r.req.base_ms));
    const bool axi = r.req.axi_agent[0] != 0 || r.req.axi_agent[1] != 0;
    if (!axi)
    {
        reply.write(" axi=off\n");
    }
    else if (r.req.axi_agent[1] == 0)
    {
        reply.print(" axi=%s\n", axi_name(r.req.axi_agent[0]));
    }
    else
    {
        reply.print(" axi=%s,%s\n", axi_name(r.req.axi_agent[0]), axi_name(r.req.axi_agent[1]));
    }
    print_flow(reply, "p4c6", r.p4c6);
    print_flow(reply, "c6p4", r.c6p4);
    if (r.c6_base.valid || r.p4_base.valid)
    {
        print_cpu(reply, "base", r.c6_base, r.p4_base);
    }
    if (r.c6_load.valid || r.p4_load.valid)
    {
        print_cpu(reply, "load", r.c6_load, r.p4_load);
    }
    if (r.req.probe != sdio_test_probe::off)
    {
        reply.print("test_sdio_stat membus=base mem=%s", sdio_probe_name(r.req.probe));
        print_probe(reply, "c6", r.c6_base);
        print_probe(reply, "p4", r.p4_base);
        reply.print("\ntest_sdio_stat membus=load mem=%s", sdio_probe_name(r.req.probe));
        print_probe(reply, "c6", r.c6_load);
        print_probe(reply, "p4", r.p4_load);
        reply.write("\n");
    }
    if (axi && r.p4_base.valid)
    {
        print_axi(reply, "base", r.p4_base);
    }
    if (axi && r.p4_load.valid)
    {
        print_axi(reply, "load", r.p4_load);
    }
    if (r.p4_load.valid)
    {
        reply.print("test_sdio_stat link p4_credit_waits=%lu p4_rx_reads=%lu p4_tx_writes=%lu "
                    "p4_tx_slots=%lu p4_tx_msgs=%lu freq_khz=%lu link_downs=%lu\n",
                    static_cast<unsigned long>(r.p4_credit_waits),
                    static_cast<unsigned long>(r.p4_rx_reads),
                    static_cast<unsigned long>(r.p4_tx_writes),
                    static_cast<unsigned long>(r.p4_tx_slots),
                    static_cast<unsigned long>(r.p4_tx_msgs),
                    static_cast<unsigned long>(r.p4_link_freq_khz),
                    static_cast<unsigned long>(r.p4_link_downs));
    }
}
