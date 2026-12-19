#include "render/ControllerInput.h"

#include <algorithm>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QGuiApplication>

#elif defined(Q_OS_LINUX)
#include <QDir>
#include <QFile>
#include <cerrno>
#include <QFileSystemWatcher>
#include <QSocketNotifier>
#include <QTimer>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace bl::render {
namespace {

#ifdef Q_OS_WIN

// Use the declared usages, ranges and report IDs when available. In particular
// Raw Input can pad a short translation report to the longest report size.
struct Descriptor {
    std::vector<BYTE> storage;
    std::vector<HIDP_VALUE_CAPS> values;
    std::vector<HIDP_BUTTON_CAPS> buttons;

    PHIDP_PREPARSED_DATA data() { return reinterpret_cast<PHIDP_PREPARSED_DATA>(storage.data()); }

    void load(HANDLE device) {
        values.clear();
        buttons.clear();
        UINT size = 0;
        GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, nullptr, &size);
        if (!size) return;
        storage.resize(size);
        if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, storage.data(), &size) == UINT(-1)) return;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(data(), &caps) != HIDP_STATUS_SUCCESS) return;
        values.resize(caps.NumberInputValueCaps);
        if (!values.empty() && HidP_GetValueCaps(HidP_Input, values.data(), &caps.NumberInputValueCaps,
                                                  data()) != HIDP_STATUS_SUCCESS) values.clear();
        buttons.resize(caps.NumberInputButtonCaps);
        if (!buttons.empty() && HidP_GetButtonCaps(HidP_Input, buttons.data(), &caps.NumberInputButtonCaps,
                                                    data()) != HIDP_STATUS_SUCCESS) buttons.clear();
    }

    bool decode(sixaxis::State& state, std::span<BYTE> bytes) {
        if (bytes.empty()) return false;
        auto* raw = reinterpret_cast<PCHAR>(bytes.data());
        const auto size = ULONG(bytes.size());
        bool changed = false;
        for (const auto& c : values) {
            if (c.ReportID != bytes[0] || c.UsagePage != 1 || c.LogicalMax <= c.LogicalMin) continue;
            const USAGE first = c.IsRange ? c.Range.UsageMin : c.NotRange.Usage;
            const USAGE last = c.IsRange ? c.Range.UsageMax : first;
            for (USAGE axis = 0x30; axis <= 0x35; ++axis) {
                if (axis < first || axis > last) continue;
                ULONG bits = 0;
                if (HidP_GetUsageValue(HidP_Input, 1, c.LinkCollection, axis, &bits, data(), raw, size) !=
                    HIDP_STATUS_SUCCESS) continue;
                if (c.LogicalMin < 0 && c.BitSize && c.BitSize < 32 && (bits & (1UL << (c.BitSize - 1)))) {
                    bits |= ~0UL << c.BitSize;
                }
                const double centre = c.LogicalMin < 0 ? 0 : (double(c.LogicalMax) + c.LogicalMin) / 2;
                const double value = (double(LONG(bits)) - centre) / (c.LogicalMax - centre);
                state.axes[axis - 0x30] = std::clamp(value, -1., 1.);
                changed = true;
            }
        }
        for (const auto& c : buttons) {
            if (c.ReportID != bytes[0] || c.UsagePage != 9) continue;
            USAGE held[64];
            ULONG count = 64;
            if (HidP_GetUsages(HidP_Input, 9, c.LinkCollection, held, &count, data(), raw, size) !=
                HIDP_STATUS_SUCCESS) continue;
            state.buttons = 0;
            for (ULONG i = 0; i < count; ++i) {
                if (held[i] && held[i] <= 32) state.buttons |= 1u << (held[i] - 1);
            }
            changed = true;
            break;
        }
        return changed || (values.empty() && buttons.empty() && state.report(bytes));
    }
};

class Listener final : public QObject, public QAbstractNativeEventFilter {
public:
    Listener(QObject* owner, HWND window, ControllerEvent receive)
        : QObject(owner), m_receive(std::move(receive)) {
        RAWINPUTDEVICE device{1, 8, RIDEV_DEVNOTIFY, window};
        m_registered = RegisterRawInputDevices(&device, 1, sizeof(device));
        if (m_registered) QCoreApplication::instance()->installNativeEventFilter(this);
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this] {
            m_state = {};
        });
    }

    ~Listener() override {
        if (!m_registered) return;
        QCoreApplication::instance()->removeNativeEventFilter(this);
        RAWINPUTDEVICE device{1, 8, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof(device));
    }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
        const auto& msg = *static_cast<const MSG*>(message);
        if (msg.message == WM_INPUT_DEVICE_CHANGE && msg.wParam == GIDC_REMOVAL &&
            reinterpret_cast<HANDLE>(msg.lParam) == m_device) {
            m_device = nullptr;
            m_receive(m_state = {});
        }
        if (msg.message != WM_INPUT) return false;
        UINT size = 0;
        const auto handle = reinterpret_cast<HRAWINPUT>(msg.lParam);
        GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
        if (size < sizeof(RAWINPUTHEADER) + 8) return false;
        m_buffer.resize(size);
        if (GetRawInputData(handle, RID_INPUT, m_buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size)
            return false;
        const auto& input = *reinterpret_cast<const RAWINPUT*>(m_buffer.data());
        if (input.header.dwType != RIM_TYPEHID) return false;
        if (input.header.hDevice != m_device) {
            RID_DEVICE_INFO info{};
            info.cbSize = sizeof(info);
            UINT length = sizeof(info);
            if (GetRawInputDeviceInfoW(input.header.hDevice, RIDI_DEVICEINFO, &info, &length) == UINT(-1) ||
                info.hid.usUsagePage != 1 || info.hid.usUsage != 8) return false;
            m_device = input.header.hDevice;
            m_state = {};
            m_descriptor.load(m_device);
        }
        auto& hid = reinterpret_cast<RAWINPUT*>(m_buffer.data())->data.hid;
        if (!hid.dwSizeHid || hid.dwCount > (size - sizeof(RAWINPUTHEADER) - 8) / hid.dwSizeHid) return false;
        for (DWORD i = 0; i < hid.dwCount; ++i) {
            if (m_descriptor.decode(m_state, {hid.bRawData + i * hid.dwSizeHid, hid.dwSizeHid})) {
                m_receive(m_state);
            }
        }
        return false; // let the window dispose of the raw input
    }

private:
    ControllerEvent m_receive;
    bool m_registered = false;
    HANDLE m_device = nullptr;
    sixaxis::State m_state;
    Descriptor m_descriptor;
    std::vector<BYTE> m_buffer;
};

#elif defined(Q_OS_LINUX)

class Listener final : public QObject {
public:
    Listener(QObject* owner, ControllerEvent receive) : QObject(owner), m_receive(std::move(receive)) {
        connect(&m_watch, &QFileSystemWatcher::directoryChanged, this, [this] {
            QTimer::singleShot(250, this, [this] { find(); });
        });
        m_watch.addPath(QStringLiteral("/dev"));
        m_idle.setSingleShot(true);
        connect(&m_idle, &QTimer::timeout, this, [this] {
            m_state.axes = {};
            m_receive(m_state);
        });
        find();
    }

    ~Listener() override {
        if (m_fd >= 0) close(m_fd);
    }

private:
    void find() {
        if (m_fd >= 0) return;
        const QDir dir(QStringLiteral("/dev/input"));
        if (!dir.exists()) return;
        if (!m_watch.directories().contains(dir.path())) m_watch.addPath(dir.path());
        for (const auto& name : dir.entryList({"event*"}, QDir::System | QDir::Files)) {
            const int fd = open(QFile::encodeName(dir.filePath(name)).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            unsigned long absolute = 0, relative = 0;
            ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absolute)), &absolute);
            ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relative)), &relative);
            if ((absolute & 63) != 63 && (relative & 63) != 63) {
                close(fd);
                continue;
            }
            // Game controllers can also expose six axes, with triggers that
            // rest at one end of the range. Leave those devices alone.
            unsigned char keys[(KEY_MAX + 8) / 8]{};
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
            const auto key = [&](int code) { return keys[code / 8] & (1 << (code % 8)); };
            if (key(BTN_GAMEPAD) || key(BTN_TRIGGER)) {
                close(fd);
                continue;
            }
            m_relative = (relative & 63) == 63;
            for (int i = 0; i < 6; ++i) {
                input_absinfo axis{};
                if (!m_relative && ioctl(fd, EVIOCGABS(ABS_X + i), &axis) == 0) {
                    m_center[i] = axis.minimum < 0 ? 0. : (double(axis.minimum) + axis.maximum) / 2;
                    m_range[i] = std::max(1., axis.maximum - m_center[i]);
                } else {
                    m_center[i] = 0;
                    m_range[i] = 350;
                }
            }
            m_fd = fd;
            m_reader = new QSocketNotifier(fd, QSocketNotifier::Read, this);
            connect(m_reader, &QSocketNotifier::activated, this, [this] { readEvents(); });
            break;
        }
    }

    void readEvents() {
        input_event e{};
        ssize_t n;
        while ((n = read(m_fd, &e, sizeof(e))) == sizeof(e)) {
            if (e.type == (m_relative ? EV_REL : EV_ABS) && e.code < 6) {
                m_state.axes[e.code] = std::clamp((e.value - m_center[e.code]) / m_range[e.code], -1., 1.);
                if (m_relative) m_idle.start(100);
            } else if (e.type == EV_KEY && e.code >= BTN_0 && e.code < BTN_0 + 32) {
                const auto bit = 1u << (e.code - BTN_0);
                if (e.value) m_state.buttons |= bit;
                else m_state.buttons &= ~bit;
            } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
                m_receive(m_state);
            }
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        m_idle.stop();
        m_reader->setEnabled(false);
        m_reader->deleteLater();
        close(m_fd);
        m_fd = -1;
        m_receive(m_state = {});
        find();
    }

    ControllerEvent m_receive;
    QFileSystemWatcher m_watch;
    QSocketNotifier* m_reader = nullptr;
    QTimer m_idle;
    int m_fd = -1;
    bool m_relative = false;
    sixaxis::State m_state;
    sixaxis::Axes m_center{}, m_range{};
};

#endif
} // namespace

void listenForController(QObject* owner, quintptr window, ControllerEvent receive) {
#ifdef Q_OS_WIN
    new Listener(owner, reinterpret_cast<HWND>(window), std::move(receive));
#elif defined(Q_OS_LINUX)
    Q_UNUSED(window);
    new Listener(owner, std::move(receive));
#else
    Q_UNUSED(owner);
    Q_UNUSED(window);
    Q_UNUSED(receive);
#endif
}

} // namespace bl::render
