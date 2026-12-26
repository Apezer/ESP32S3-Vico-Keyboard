/**
 * @file usb_microphone.cpp
 * @brief 通过 Arduino-ESP32 2.x 的自定义 TinyUSB 驱动接口实现只输入的 UAC2。
 *
 * 原有 HID 注册在前。音频另占一个等时 IN 端点，既不使用 HID 报告，
 * 也不在 USB 任务中安装驱动、等待采样或进行 Opus 编码。
 */
#include "usb_microphone.h"
#include "microphone.h"
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <esp32-hal-tinyusb.h>
#include <tusb.h>
#include <class/audio/audio.h>
#include <device/usbd_pvt.h>
#include <soc/usb_struct.h>
#include <soc/usb_reg.h>

namespace {
constexpr uint8_t CLOCK_ID = 4, MIC_ID = 1, OUTPUT_ID = 3;
constexpr uint16_t MAX_BYTES = Microphone::USB_MAX_SAMPLES * sizeof(int16_t);
constexpr uint16_t ENTITY_BYTES = TUD_AUDIO_DESC_CLK_SRC_LEN + TUD_AUDIO_DESC_INPUT_TERM_LEN +
                                  TUD_AUDIO_DESC_OUTPUT_TERM_LEN;
constexpr uint16_t DESC_BYTES = TUD_AUDIO_DESC_IAD_LEN + TUD_AUDIO_DESC_STD_AC_LEN +
    TUD_AUDIO_DESC_CS_AC_LEN + ENTITY_BYTES + 2 * TUD_AUDIO_DESC_STD_AS_INT_LEN +
    TUD_AUDIO_DESC_CS_AS_INT_LEN + TUD_AUDIO_DESC_TYPE_I_FORMAT_LEN +
    TUD_AUDIO_DESC_STD_AS_ISO_EP_LEN + TUD_AUDIO_DESC_CS_AS_ISO_EP_LEN;
constexpr uint8_t CLOCK_CONTROLS = (AUDIO_CTRL_R << AUDIO_CLOCK_SOURCE_CTRL_CLK_FRQ_POS) |
                                   (AUDIO_CTRL_R << AUDIO_CLOCK_SOURCE_CTRL_CLK_VAL_POS);
constexpr uint8_t EP_ATTR = TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ASYNCHRONOUS | TUSB_ISO_EP_ATT_DATA;

uint8_t controlItf = 0xff;
uint8_t streamItf = 0xff;
uint8_t endpoint = 0;
std::atomic<bool> streaming{false};
// DCD 以 32 位字读取 FIFO，34 字节的最大包也要预留完整的最后一个字。
alignas(4) int16_t packet[Microphone::USB_MAX_SAMPLES + 1];

uint16_t descriptor(uint8_t *dst, uint8_t *next) {
    const uint8_t ep = tinyusb_get_free_in_endpoint();
    if (!ep) return 0;
    endpoint = 0x80 | ep;
    controlItf = (*next)++;
    streamItf = (*next)++;
    const uint8_t name = tinyusb_add_string_descriptor("Vico Keyboard Microphone");
    // 单一固定时钟，麦克风直连 USB 输出终端。未实现的音量/静音控件不对主机声明。
    const uint8_t bytes[] = {
        TUD_AUDIO_DESC_IAD(controlItf, 2, name),
        TUD_AUDIO_DESC_STD_AC(controlItf, 0, name),
        TUD_AUDIO_DESC_CS_AC(0x0200, AUDIO_FUNC_MICROPHONE, ENTITY_BYTES, 0),
        TUD_AUDIO_DESC_CLK_SRC(CLOCK_ID, AUDIO_CLOCK_SOURCE_ATT_INT_FIX_CLK, CLOCK_CONTROLS, 0, 0),
        TUD_AUDIO_DESC_INPUT_TERM(MIC_ID, AUDIO_TERM_TYPE_IN_GENERIC_MIC, 0, CLOCK_ID, 1, 0, 0, 0, name),
        TUD_AUDIO_DESC_OUTPUT_TERM(OUTPUT_ID, AUDIO_TERM_TYPE_USB_STREAMING, 0, MIC_ID, CLOCK_ID, 0, 0),
        TUD_AUDIO_DESC_STD_AS_INT(streamItf, 0, 0, 0),
        TUD_AUDIO_DESC_STD_AS_INT(streamItf, 1, 1, 0),
        TUD_AUDIO_DESC_CS_AS_INT(OUTPUT_ID, 0, AUDIO_FORMAT_TYPE_I, AUDIO_DATA_FORMAT_TYPE_I_PCM, 1, 0, 0),
        TUD_AUDIO_DESC_TYPE_I_FORMAT(2, 16),
        TUD_AUDIO_DESC_STD_AS_ISO_EP(endpoint, EP_ATTR, MAX_BYTES, 1),
        TUD_AUDIO_DESC_CS_AS_ISO_EP(0, 0, 0, 0)
    };
    static_assert(sizeof(bytes) == DESC_BYTES, "UAC2 descriptor length mismatch");
    memcpy(dst, bytes, sizeof(bytes));
    return sizeof(bytes);
}

void reset(uint8_t) { streaming = false; }
void initAudio() { reset(0); }

uint16_t openAudio(uint8_t port, const tusb_desc_interface_t *itf, uint16_t remaining) {
    // TinyUSB 已解析 IAD，此处返回两个关联接口的总长度，不能吞掉其他 HID 接口。
    constexpr uint16_t length = DESC_BYTES - TUD_AUDIO_DESC_IAD_LEN;
    if (itf->bInterfaceClass != TUSB_CLASS_AUDIO || itf->bInterfaceNumber != controlItf ||
        itf->bInterfaceSubClass != AUDIO_SUBCLASS_CONTROL || remaining < length) return 0;
    const auto *ep = reinterpret_cast<const tusb_desc_endpoint_t *>(
        reinterpret_cast<const uint8_t *>(itf) + length -
        TUD_AUDIO_DESC_CS_AS_ISO_EP_LEN - TUD_AUDIO_DESC_STD_AS_ISO_EP_LEN);
    // 当前 ESP32-S3 DCD 不提供单端点 close。每次配置只分配一次 FIFO，
    // 用户反复打开/关闭录音时仅切换是否提交数据，不反复分配硬件 FIFO。
    if (ep->bEndpointAddress != endpoint || !usbd_edpt_open(port, ep)) return 0;
    return length;
}

bool submit(uint8_t port) {
    if (usbd_edpt_busy(port, endpoint)) return true;
    const uint16_t bytes = Microphone::readUsb(packet) * sizeof(int16_t);
    // Arduino 2.0.17 的 dcd_esp32sx 不替等时 IN 设置奇偶帧，选择下一个 1 ms 帧。
    const bool odd = USB0.dsts & (1u << USB_SOFFN_S);
    USB0.in_ep_reg[endpoint & 0x0f].diepctl |= odd ? USB_DI_SETD0PID1 : USB_DI_SETD1PID1;
    return usbd_edpt_xfer(port, endpoint, reinterpret_cast<uint8_t *>(packet), bytes);
}

bool transfer(uint8_t port, uint8_t ep, xfer_result_t, uint32_t) {
    if (ep != endpoint) return false;
    return !streaming || submit(port);
}

bool control(uint8_t port, uint8_t stage, const tusb_control_request_t *req) {
    if (stage != CONTROL_STAGE_SETUP) return true;
    const bool as = req->wIndex == streamItf;
    if (req->bmRequestType == 0x81 && req->bRequest == TUSB_REQ_GET_INTERFACE &&
        (as || req->wIndex == controlItf)) {
        static uint8_t alt;
        alt = as && streaming ? 1 : 0;
        return tud_control_xfer(port, req, &alt, sizeof(alt));
    }
    if (req->bmRequestType == 0x01 && req->bRequest == TUSB_REQ_SET_INTERFACE && as &&
        req->wValue <= 1 && req->wLength == 0) {
        // 只有主机选择备用接口 1 才开始采集；备用接口 0 不占音频带宽。
        streaming = req->wValue == 1;
        if (streaming && !submit(port)) {
            streaming = false;
            return false;
        }
        return tud_control_status(port, req);
    }
    // UAC2 时钟查询：当前采样率、唯一支持的频段以及时钟有效状态。
    if (req->bmRequestType != 0xa1 || req->wIndex != ((CLOCK_ID << 8) | controlItf)) return false;
    static uint32_t rate = Microphone::SAMPLE_RATE;
    static uint8_t range[] = {1, 0, U32_TO_U8S_LE(Microphone::SAMPLE_RATE),
                              U32_TO_U8S_LE(Microphone::SAMPLE_RATE), 0, 0, 0, 0};
    static uint8_t valid = 1;
    if (req->wValue == (AUDIO_CS_CTRL_SAM_FREQ << 8)) {
        if (req->bRequest == AUDIO_CS_REQ_CUR) return tud_control_xfer(port, req, &rate, sizeof(rate));
        if (req->bRequest == AUDIO_CS_REQ_RANGE) return tud_control_xfer(port, req, range, sizeof(range));
    }
    if (req->wValue == (AUDIO_CS_CTRL_CLK_VALID << 8) && req->bRequest == AUDIO_CS_REQ_CUR)
        return tud_control_xfer(port, req, &valid, sizeof(valid));
    return false;
}
}

extern "C" const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *count) {
    static const usbd_class_driver_t driver = {
#if CFG_TUSB_DEBUG >= CFG_TUD_LOG_LEVEL
        "Vico UAC2",
#endif
        initAudio, reset, openAudio, control, transfer, nullptr
    };
    *count = 1;
    return &driver;
}

// 上报实际注册结果，而非尚未生效的 NVS 设置。默认不向系统暴露麦克风。
static bool registered = false;
static bool requested = false;

void UsbMicrophone::loadSettings() {
    Preferences prefs;
    if (!prefs.begin("vico-mic", true)) return;
    requested = prefs.getBool("enabled", false);
    prefs.end();
}

bool UsbMicrophone::configured() { return requested; }

bool UsbMicrophone::registerInterface() {
    if (!requested) return true;
    registered = tinyusb_enable_interface(USB_INTERFACE_CUSTOM, DESC_BYTES, descriptor) == ESP_OK;
    return registered;
}

bool UsbMicrophone::enabled() { return registered; }

bool UsbMicrophone::saveEnabled(bool value) {
    Preferences prefs;
    if (!prefs.begin("vico-mic", false)) return false;
    const bool saved = prefs.putBool("enabled", value) == 1;
    prefs.end();
    if (saved) requested = value;
    return saved;
}

void UsbMicrophone::service(bool mounted) {
    Microphone::serviceUsb(mounted && streaming && !tud_suspended());
}

void UsbMicrophone::disconnect() {
    streaming = false;
    Microphone::serviceUsb(false);
}
