#include "application.h"
#include "audio/codecs/no_audio_codec.h"
#include "button.h"
#include "config.h"
#include "pocket_oled_display.h"
#include "wifi_board.h"

#include <esp_adc/adc_continuous.h>
#include <soc/soc_caps.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <cstdint>
#include <climits>
#include <algorithm>
#include <vector>

#define TAG "ESP32C3SuperMini"

namespace {

// MAX9814 is an analog microphone amplifier. Its output is sampled by ADC1,
// while MAX98357A keeps using the I2S TX channel for speaker playback.
// The ESP32-C3 has one I2S controller, so this board uses I2S TX only.
class PocketAudioCodec : public NoAudioCodec {
private:
    adc_continuous_handle_t adc_handle_ = nullptr;
    int32_t previous_input_ = 0;
    int32_t previous_output_ = 0;
    int32_t gain_q12_ = 4096;

    void InitializeSpeakerI2S(int sample_rate) {
        i2s_chan_config_t chan_cfg = {
            .id = XIAOZHI_I2S_PORT(0),
            .role = I2S_ROLE_MASTER,
            .dma_desc_num = AUDIO_CODEC_DMA_DESC_NUM,
            .dma_frame_num = AUDIO_CODEC_DMA_FRAME_NUM,
            .auto_clear_after_cb = true,
            .auto_clear_before_cb = false,
            .intr_priority = 0,
        };
        ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_handle_, nullptr));

        i2s_std_config_t std_cfg = {
            .clk_cfg = {
                .sample_rate_hz = static_cast<uint32_t>(sample_rate),
                .clk_src = I2S_CLK_SRC_DEFAULT,
                .mclk_multiple = I2S_MCLK_MULTIPLE_256,
#ifdef I2S_HW_VERSION_2
                .ext_clk_freq_hz = 0,
#endif
            },
            .slot_cfg = {
                .data_bit_width = I2S_DATA_BIT_WIDTH_32BIT,
                .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
                .slot_mode = I2S_SLOT_MODE_MONO,
                .slot_mask = I2S_STD_SLOT_LEFT,
                .ws_width = I2S_DATA_BIT_WIDTH_32BIT,
                .ws_pol = false,
                .bit_shift = true,
#ifdef I2S_HW_VERSION_2
                .left_align = true,
                .big_endian = false,
                .bit_order_lsb = false,
#endif
            },
            .gpio_cfg = {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = AUDIO_I2S_GPIO_BCLK,
                .ws = AUDIO_I2S_GPIO_WS,
                .dout = AUDIO_I2S_GPIO_DOUT,
                .din = I2S_GPIO_UNUSED,
                .invert_flags = {
                    .mclk_inv = false,
                    .bclk_inv = false,
                    .ws_inv = false,
                },
            },
        };
        ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_handle_, &std_cfg));
    }

    void InitializeMicrophoneADC() {
        adc_continuous_handle_cfg_t handle_cfg = {
            .max_store_buf_size = 2048,
            .conv_frame_size = 256,
        };
        ESP_ERROR_CHECK(adc_continuous_new_handle(&handle_cfg, &adc_handle_));

        adc_digi_pattern_config_t pattern = {
            .atten = ADC_ATTEN_DB_12,
            .channel = static_cast<uint8_t>(MIC_ADC_CHANNEL),
            .unit = ADC_UNIT_1,
            .bit_width = ADC_BITWIDTH_12,
        };

        adc_continuous_config_t adc_cfg = {
            .pattern_num = 1,
            .adc_pattern = &pattern,
            .sample_freq_hz = static_cast<uint32_t>(AUDIO_INPUT_SAMPLE_RATE),
            .conv_mode = ADC_CONV_SINGLE_UNIT_1,
            .format = ADC_DIGI_OUTPUT_FORMAT_TYPE2,
        };
        ESP_ERROR_CHECK(adc_continuous_config(adc_handle_, &adc_cfg));
        ESP_LOGI(TAG, "MAX9814 ADC initialized on GPIO%d", MIC_ADC_GPIO);
    }

public:
    PocketAudioCodec(int sample_rate)
        : NoAudioCodec() {
        input_sample_rate_ = sample_rate;
        output_sample_rate_ = sample_rate;
        input_channels_ = 1;
        output_channels_ = 1;
        duplex_ = false;

        InitializeSpeakerI2S(sample_rate);
        InitializeMicrophoneADC();
        ESP_LOGI(TAG, "MAX9814 + MAX98357A audio codec initialized");
    }

    ~PocketAudioCodec() override {
        if (input_enabled_ && adc_handle_ != nullptr) {
            adc_continuous_stop(adc_handle_);
        }
        if (adc_handle_ != nullptr) {
            adc_continuous_deinit(adc_handle_);
            adc_handle_ = nullptr;
        }
    }

protected:
    int Read(int16_t* dest, int samples) override {
        if (!input_enabled_ || adc_handle_ == nullptr || samples <= 0) {
            return 0;
        }

        // Read ADC conversion records. On ESP32-C3, TYPE2 exposes channel/data.
        uint8_t raw_buffer[512];
        int produced = 0;
        while (produced < samples) {
            const size_t wanted = std::min(
                sizeof(raw_buffer),
                static_cast<size_t>(samples - produced) * SOC_ADC_DIGI_RESULT_BYTES);
            uint32_t bytes_read = 0;
            esp_err_t err = adc_continuous_read(adc_handle_, raw_buffer, wanted,
                                                &bytes_read, 30);
            if (err == ESP_ERR_TIMEOUT) {
                break;
            }
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "ADC read failed: %s", esp_err_to_name(err));
                break;
            }

            for (uint32_t offset = 0;
                 offset + SOC_ADC_DIGI_RESULT_BYTES <= bytes_read && produced < samples;
                 offset += SOC_ADC_DIGI_RESULT_BYTES) {
                const auto* record = reinterpret_cast<const adc_digi_output_data_t*>(
                    raw_buffer + offset);
                if (record->type2.channel != MIC_ADC_CHANNEL) {
                    continue;
                }

                // MAX9814 output is biased around mid-supply. Remove its DC
                // component with a first-order high-pass filter before AGC.
                const int32_t input =
                    (static_cast<int32_t>(record->type2.data) - 2048) << 4;
                const int32_t filtered = input - previous_input_ +
                    static_cast<int32_t>((static_cast<int64_t>(previous_output_) * 32604) >> 15);
                previous_input_ = input;
                previous_output_ = filtered;

                // Keep a conservative fixed gain. MAX9814 already contains AGC;
                // this digital stage only raises quieter module/output levels.
                int32_t amplified = filtered * 2;
                if (amplified > INT16_MAX) amplified = INT16_MAX;
                if (amplified < INT16_MIN) amplified = INT16_MIN;
                dest[produced++] = static_cast<int16_t>(amplified);
            }
        }

        // Always return a complete audio block; missing samples become silence.
        // This avoids stale/uninitialized samples if ADC delivery is briefly late.
        if (produced < samples) {
            std::fill(dest + produced, dest + samples, 0);
        }
        return samples;
    }

    void EnableInput(bool enable) override {
        if (enable == input_enabled_) {
            return;
        }
        if (enable) {
            ESP_ERROR_CHECK(adc_continuous_start(adc_handle_));
            previous_input_ = 0;
            previous_output_ = 0;
        } else {
            ESP_ERROR_CHECK(adc_continuous_stop(adc_handle_));
        }
        AudioCodec::EnableInput(enable);
    }
};

}  // namespace

class ESP32C3SuperMiniBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t display_i2c_bus_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    Display* display_ = nullptr;
    Button action_button_;

    void InitializeDisplayI2c() {
        i2c_master_bus_config_t bus_config = {};
        bus_config.i2c_port = I2C_NUM_0;
        bus_config.sda_io_num = DISPLAY_SDA_PIN;
        bus_config.scl_io_num = DISPLAY_SCL_PIN;
        bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_config.glitch_ignore_cnt = 7;
        bus_config.intr_priority = 0;
        bus_config.trans_queue_depth = 0;
        bus_config.flags.enable_internal_pullup = 1;
        ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &display_i2c_bus_));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_i2c_config_t io_config = {};
        io_config.dev_addr = 0x3C;
        io_config.scl_speed_hz = 400 * 1000;
        io_config.control_phase_bytes = 1;
        io_config.dc_bit_offset = 6;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;

        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(display_i2c_bus_, &io_config, &panel_io_));

        esp_lcd_panel_ssd1306_config_t ssd1306_config = {};
        ssd1306_config.height = DISPLAY_HEIGHT;

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.bits_per_pixel = 1;
        panel_config.vendor_config = &ssd1306_config;

        ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, true));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

        display_ = new PocketOledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                         DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
    }

    void InitializeButton() {
        action_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
        action_button_.OnLongPress([this]() { EnterWifiConfigMode(); });
    }

public:
    ESP32C3SuperMiniBoard() : action_button_(ACTION_BUTTON_GPIO) {
        InitializeDisplayI2c();
        InitializeDisplay();
        InitializeButton();
        ESP_LOGI(TAG, "ESP32-C3 SuperMini initialized");
    }

    AudioCodec* GetAudioCodec() override {
        static PocketAudioCodec audio_codec(AUDIO_INPUT_SAMPLE_RATE);
        return &audio_codec;
    }

    Display* GetDisplay() override { return display_; }

    std::string GetWifiHostnamePrefix() const override { return "pocket-wall-e"; }
};

DECLARE_BOARD(ESP32C3SuperMiniBoard);
