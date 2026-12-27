#ifndef WINJECT_WIFI_TX_H_
#define WINJECT_WIFI_TX_H_

#include "config.h"
#include "mplane_backend.h"
#include "packet.h"
#include "tx_dropper.h"
#include "tx_power_map.h"

#include <atomic>
#include <optional>
#include <stddef.h>
#include <stdint.h>

#include "bfc-esp32/wait_free_queue.hpp"
#include "esp_wifi_types.h"
#include "freertos/FreeRTOS.h"

class wifi;

// Raw 802.11 inject: producers enqueue MPDUs, one task submits them to
// esp_wifi_80211_tx with at most WIFI_RADIO_MAX_IN_FLIGHT outstanding.
class wifi_tx
{
    friend class wifi;

public:
    static constexpr uint8_t k_queue_max = WIFI_TX_QUEUE_MAX;

    wifi_tx(const wifi_tx&) = delete;
    wifi_tx& operator=(const wifi_tx&) = delete;

    // capacity: tune tx_queue_sz (1..k_queue_max). Call once before start().
    bool init(uint8_t capacity);
    bool start(BaseType_t core = WIFI_RADIO_TASK_CORE,
               UBaseType_t prio = WIFI_RADIO_TASK_PRIO,
               uint32_t stack_bytes = 6144);

    // Any task (EMAC RX, test_wifi_tx). Consumes pkt; on false it was dropped.
    // A frame taken by test_tx_drop returns true.
    bool enqueue(packet&& pkt);
    // Frames waiting for the inject task.
    uint8_t queue_size() const;
    bool queue_full() const;
    // Frames submitted to the driver whose TX-done has not fired yet.
    uint8_t in_flight() const;

    // test_tx_drop: frames it takes are discarded by enqueue before the TX
    // queue, and counted only in its own stats.
    void set_drop(const tx_drop_config& cfg);
    void drop_stat(bool clear, tx_drop_config* cfg, tx_drop_stats* stats);

    uint32_t dropped_invalid_frame() const;
    uint32_t dropped_tx_queue() const;
    uint32_t dropped_wifi() const;
    uint32_t air_pkt() const;
    // Diagnostics (UART `mon`): esp_wifi_80211_tx calls, NO_MEM returns, and
    // submits that had to wait for the in-flight cap.
    uint32_t submits() const;
    uint32_t nomem() const;
    uint32_t slot_waits() const;
    void note_invalid_frame();
    // TX power in force after the last apply_power, dBm at the antenna
    // connector (driver read-back through tx_power_map); false until one
    // read back succeeded.
    bool applied_dbm(int8_t* out) const;
    // dBm <-> driver calibration in use (see tx_power_map.h).
    tx_power_map::cal tx_cal() const;

private:
    explicit wifi_tx(wifi& radio);

    void run();
    bool test_drop();
    bool inject_retry(const uint8_t* frame, size_t len);
    void wait_for_driver_slot();
    bool release_driver_slot();
    void reset_in_flight();
    void note_inject_fail(esp_err_t err);

    // Called with wifi::lock held (console task).
    bool apply_power();
    bool apply_cca();
    bool apply_tx_done_cb();
    int8_t power_dbm() const;
    bool cca_enabled() const;
    bool set_cca_enabled(bool enabled);
    bool set_tx_power(int8_t dbm);
    bool set_edca(const radio_tx_edca_patch& patch);
    radio_tx_edca edca() const;
    // Before the radio is up: stored only. After: re-applies the power.
    bool set_tx_cal(const tx_power_map::cal& cal, bool apply);

    static void task(void* arg);
    static void on_tx_done(const esp_80211_tx_info_t* info);

    wifi& radio;
    bfc::wait_free_queue<std::optional<packet>, k_queue_max> q;
    bool cca_enabled_ = true;
    bool phy_cca_off = false;
    radio_tx_edca edca_;
    // Requested, normalized dBm (see tx_power_map.h).
    int8_t tx_power_dbm = WIFI_DEFAULT_TX_POWER_DBM;
    tx_power_map::cal cal_ = tx_power_map::default_cal();
    // INT8_MIN until a read-back has succeeded.
    std::atomic<int8_t> applied_dbm_{INT8_MIN};
    std::atomic<uint32_t> in_flight_{0};
    std::atomic<uint32_t> dropped_invalid_frame_{0};
    std::atomic<uint32_t> dropped_tx_queue_{0};
    std::atomic<uint32_t> dropped_wifi_{0};
    std::atomic<uint32_t> air_pkt_{0};
    std::atomic<uint32_t> submits_{0};
    std::atomic<uint32_t> nomem_{0};
    std::atomic<uint32_t> slot_waits_{0};
    std::atomic<int64_t> last_progress_us_{0};
    std::atomic<uint32_t> stall_us_{WIFI_TX_STALL_US};
    uint8_t burst_sent_ = 0;
    uint32_t fail_count_ = 0;
    int64_t fail_log_us_ = 0;
    TaskHandle_t task_handle_ = nullptr;
    // dropper_ is shared by the m-plane and producer tasks under drop_mux_.
    tx_dropper dropper_;
    portMUX_TYPE drop_mux_ = portMUX_INITIALIZER_UNLOCKED;
    std::atomic<bool> drop_on_{false};
};

#endif  // WINJECT_WIFI_TX_H_
