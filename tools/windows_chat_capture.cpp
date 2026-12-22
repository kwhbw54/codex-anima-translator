#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <pcap/pcap.h>

#include "ipv4_chat_packet.h"
#include "windows_game_window.h"

#include <QByteArray>
#include <QHostAddress>
#include <QThread>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace {

constexpr quint16 GameServerPort = 9637;
constexpr int SnapshotBytes = 65535;
using Clock = cact::TcpReassembler::Clock;

struct GameFlow {
    DWORD process;
    cact::Ipv4Endpoint server;
    cact::Ipv4Endpoint client;
    bool operator==(const GameFlow &) const = default;
};

struct GameWindow {
    DWORD process = 0;
    bool ambiguous = false;
};

BOOL CALLBACK inspectWindow(HWND window, LPARAM data)
{
    auto &game = *reinterpret_cast<GameWindow *>(data);
    if (!cact::isCodexAnimaWindow(window)) {
        return TRUE;
    }
    if (game.process) {
        game.ambiguous = true;
        return FALSE;
    }
    GetWindowThreadProcessId(window, &game.process);
    return TRUE;
}

GameWindow findGameWindow()
{
    GameWindow game;
    EnumWindows(inspectWindow, reinterpret_cast<LPARAM>(&game));
    return game;
}

std::optional<GameFlow> findGameFlow(DWORD process)
{
    DWORD size = 0;
    constexpr auto Table = TCP_TABLE_OWNER_PID_CONNECTIONS;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, Table, 0) != ERROR_INSUFFICIENT_BUFFER ||
        size < sizeof(DWORD) || size > 16 * 1024 * 1024) {
        return {};
    }
    auto buffer = std::make_unique<char[]>(size);
    const auto capacity = size;
    if (GetExtendedTcpTable(buffer.get(), &size, FALSE, AF_INET, Table, 0) != NO_ERROR) {
        return {};
    }
    constexpr auto tableOffset = offsetof(MIB_TCPTABLE_OWNER_PID, table);
    DWORD count = 0;
    std::memcpy(&count, buffer.get(), sizeof(count));
    if (capacity < tableOffset || count > (capacity - tableOffset) / sizeof(MIB_TCPROW_OWNER_PID)) {
        return {};
    }
    std::optional<GameFlow> flow;
    for (DWORD id = 0; id < count; ++id) {
        MIB_TCPROW_OWNER_PID row{};
        std::memcpy(&row, buffer.get() + tableOffset + id * sizeof(row), sizeof(row));
        const auto port = ntohs(static_cast<u_short>(row.dwRemotePort));
        if (row.dwOwningPid != process || row.dwState != MIB_TCP_STATE_ESTAB || port != GameServerPort) {
            continue;
        }
        if (flow) {
            return {};
        }
        flow.emplace(GameFlow{process, {ntohl(row.dwRemoteAddr), port},
                              {ntohl(row.dwLocalAddr), ntohs(static_cast<u_short>(row.dwLocalPort))}});
    }
    return flow;
}

HMODULE loadInstalledNpcap()
{
    std::array<wchar_t, MAX_PATH> directory{};
    const auto size = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (size == 0 || size >= directory.size()) {
        return nullptr;
    }
    auto path = std::wstring(directory.data(), size) + L"\\Npcap\\wpcap.dll";
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

class Npcap final {
    HMODULE module_ = loadInstalledNpcap();

    template <typename Function>
    Function symbol(const char *name) const
    {
        return module_ ? reinterpret_cast<Function>(GetProcAddress(module_, name)) : nullptr;
    }

public:
    ~Npcap()
    {
        if (module_) {
            FreeLibrary(module_);
        }
    }

    const decltype(&pcap_findalldevs) findDevices = symbol<decltype(findDevices)>("pcap_findalldevs");
    const decltype(&pcap_freealldevs) freeDevices = symbol<decltype(freeDevices)>("pcap_freealldevs");
    const decltype(&pcap_open_live) open = symbol<decltype(open)>("pcap_open_live");
    const decltype(&pcap_close) close = symbol<decltype(close)>("pcap_close");
    const decltype(&pcap_compile) compile = symbol<decltype(compile)>("pcap_compile");
    const decltype(&pcap_setfilter) setFilter = symbol<decltype(setFilter)>("pcap_setfilter");
    const decltype(&pcap_freecode) freeCode = symbol<decltype(freeCode)>("pcap_freecode");
    const decltype(&pcap_setnonblock) setNonblocking = symbol<decltype(setNonblocking)>("pcap_setnonblock");
    const decltype(&pcap_datalink) dataLink = symbol<decltype(dataLink)>("pcap_datalink");
    const decltype(&pcap_next_ex) next = symbol<decltype(next)>("pcap_next_ex");

    [[nodiscard]] bool available() const
    {
        return findDevices && freeDevices && open && close && compile && setFilter && freeCode &&
            setNonblocking && dataLink && next;
    }
};

QByteArray findCaptureDevice(const Npcap &npcap, quint32 localAddress)
{
    std::array<char, PCAP_ERRBUF_SIZE> error{};
    pcap_if_t *first = nullptr;
    if (npcap.findDevices(&first, error.data()) != 0) {
        return {};
    }
    const std::unique_ptr<pcap_if_t, decltype(npcap.freeDevices)> devices(first, npcap.freeDevices);
    QByteArray selected;
    for (auto *device = first; device; device = device->next) {
        for (auto *address = device->addresses; address; address = address->next) {
            if (address->addr && address->addr->sa_family == AF_INET &&
                ntohl(reinterpret_cast<const sockaddr_in *>(address->addr)->sin_addr.s_addr) == localAddress) {
                if (!selected.isEmpty()) {
                    return {};
                }
                selected = device->name;
                break;
            }
        }
    }
    return selected;
}

bool installInboundFilter(const Npcap &npcap, pcap_t *capture, const GameFlow &flow)
{
    const auto expression = QStringLiteral("ip and tcp and src host %1 and src port %2 and dst host %3 and dst port %4")
        .arg(QHostAddress(flow.server.address).toString()).arg(flow.server.port)
        .arg(QHostAddress(flow.client.address).toString()).arg(flow.client.port).toLatin1();
    bpf_program filter{};
    if (npcap.compile(capture, &filter, expression.constData(), 1, PCAP_NETMASK_UNKNOWN) != 0) {
        return false;
    }
    const bool accepted = npcap.setFilter(capture, &filter) == 0;
    npcap.freeCode(&filter);
    return accepted;
}

void reportStatus(const char *status)
{
    std::fputs(status, stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

enum class CaptureResult { FlowChanged, Failed, PipeClosed };

CaptureResult captureChat(const Npcap &npcap, const GameFlow &flow, HANDLE control)
{
    const auto device = findCaptureDevice(npcap, flow.client.address);
    if (device.isEmpty()) {
        return CaptureResult::Failed;
    }
    std::array<char, PCAP_ERRBUF_SIZE> error{};
    const std::unique_ptr<pcap_t, decltype(npcap.close)> capture(
        npcap.open(device.constData(), SnapshotBytes, 0, 50, error.data()), npcap.close);
    if (!capture || npcap.dataLink(capture.get()) != DLT_EN10MB ||
        !installInboundFilter(npcap, capture.get(), flow) ||
        npcap.setNonblocking(capture.get(), 1, error.data()) != 0) {
        return CaptureResult::Failed;
    }

    cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
    reportStatus("searching_frames");
    auto nextFlowCheck = Clock::now();
    while (true) {
        if (const auto now = Clock::now(); now >= nextFlowCheck) {
            if (!PeekNamedPipe(control, nullptr, 0, nullptr, nullptr, nullptr)) {
                return CaptureResult::PipeClosed;
            }
            const auto window = findGameWindow();
            if (window.ambiguous || window.process != flow.process || findGameFlow(flow.process) != flow) {
                return CaptureResult::FlowChanged;
            }
            nextFlowCheck = now + std::chrono::milliseconds(500);
        }
        pcap_pkthdr *header = nullptr;
        const unsigned char *packet = nullptr;
        const auto status = npcap.next(capture.get(), &header, &packet);
        if (status < 0) {
            return CaptureResult::Failed;
        }
        if (status == 0) {
            QThread::msleep(15);
            continue;
        }
        if (!header || !packet || header->caplen > SnapshotBytes) {
            continue;
        }
        const QByteArrayView bytes(reinterpret_cast<const char *>(packet), header->caplen);
        if (const auto segment = cact::selectedInboundSegment(bytes, cact::PacketLink::Ethernet, flow.server, flow.client)) {
            bool closed = false;
            const bool previousSync = stream.isSynchronized();
            stream.feed(*segment, Clock::now(), [&closed](QByteArrayView line) {
                const auto size = static_cast<std::size_t>(line.size());
                if (!closed && (std::fwrite(line.data(), 1, size, stdout) != size || std::fflush(stdout) != 0)) {
                    closed = true;
                }
            });
            if (closed) {
                return CaptureResult::PipeClosed;
            }
            if (stream.isSynchronized() != previousSync) {
                reportStatus(stream.isSynchronized() ? "receiving" : "searching_frames");
            }
        }
    }
}

} // namespace

int main()
{
    // The overlay holds this pipe open for the entire capture session.
    const auto control = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(control) != FILE_TYPE_PIPE) {
        return 2;
    }
    _setmode(_fileno(stdout), _O_BINARY);
    const Npcap npcap;
    if (!npcap.available()) {
        reportStatus("npcap_missing");
        return 1;
    }
    std::string_view previousStatus;
    while (PeekNamedPipe(control, nullptr, 0, nullptr, nullptr, nullptr)) {
        const auto game = findGameWindow();
        const auto flow = game.process && !game.ambiguous ? findGameFlow(game.process) : std::nullopt;
        if (flow) {
            const auto result = captureChat(npcap, *flow, control);
            if (result == CaptureResult::PipeClosed) {
                return 0;
            }
            if (result == CaptureResult::Failed) {
                reportStatus("capture_error");
                QThread::msleep(3000);
            }
            previousStatus = {};
        } else {
            const auto *status = game.ambiguous ? "multiple_windows" : game.process ? "waiting_connection" : "waiting_game";
            if (previousStatus != status) {
                reportStatus(status);
                previousStatus = status;
            }
            QThread::msleep(900);
        }
    }
    return 0;
}
