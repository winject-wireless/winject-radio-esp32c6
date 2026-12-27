#ifndef WINJECT_MPLANE_RADIO_BACKEND_ESP_H_
#define WINJECT_MPLANE_RADIO_BACKEND_ESP_H_

#include "mplane_backend.h"

class wifi;

// mplane_radio_backend over the live ESP32 radio (wifi / wifi_tx / wifi_rx).
class radio_backend_esp : public mplane_radio_backend
{
public:
    explicit radio_backend_esp(wifi& radio);

    uint8_t tx_queue_size() const override;
    uint8_t tx_in_flight() const override;
    uint8_t rx_queue_size() const override;

    uint32_t tx_dropped_invalid_frame() const override;
    uint32_t tx_dropped_tx_queue() const override;
    uint32_t tx_dropped_wifi() const override;
    uint32_t rx_dropped_filter_mismatched() const override;
    uint32_t rx_dropped_rx_queue() const override;
    uint32_t rx_dropped_no_peer() const override;
    uint32_t rx_dropped_send_failed() const override;
    uint32_t tx_ether_pkt() const override;
    uint32_t rx_ether_pkt() const override;
    uint32_t tx_air_pkt() const override;
    uint32_t rx_air_pkt() const override;

    radio_config radio() const override;
    radio_caps caps() const override;
    bool rx_rssi(int8_t* dbm) const override;
    bool tx_power_applied_dbm(int8_t* dbm) const override;
    // Rejects unknown modulations and OFDM on channel 14 as invalid; applies
    // channel and modulation in the order that keeps each step legal.
    mplane_status set_radio(const radio_patch& patch) override;
    bool temperature_c_x10(int16_t* out) const override;
    size_t tx_cal_groups() const override;
    mplane_status tx_cal(size_t index, radio_tx_cal_curve* out) const override;
    // Unknown group / invalid curve -> invalid; stored in NVS ("txcal").
    mplane_status set_tx_cal(const radio_tx_cal_patch& patch) override;
    mplane_status tx_edca(radio_tx_edca* out) const override;
    // aifsn / cwmin stored in NVS ("txedca").
    mplane_status set_tx_edca(const radio_tx_edca_patch& patch) override;

    mac_filter rx_filter_addr3() const override;
    mplane_status set_rx_filter_addr3(const mac_filter& filter) override;

    const char* modulation_list() const override;

private:
    wifi& radio_;
};

#endif  // WINJECT_MPLANE_RADIO_BACKEND_ESP_H_
