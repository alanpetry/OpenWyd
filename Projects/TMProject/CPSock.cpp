#include "pch.h"
#include "CPSock.h"
#include <WinSock2.h>
#include "Basedef.h"
#include "TMGlobal.h"
#include "TMLog.h"

#include <cstdio>
#include <cstdint>
#include <limits>

#if defined(__EMSCRIPTEN__) || \
	(defined(OPENWYD_COMPARE) && defined(_DEBUG))
#define OPENWYD_COMPARE_INGRESS_BARRIER 1
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <emscripten/websocket.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>
#endif

int ConnectPort = 0;

namespace
{
struct WydSocketDebugState
{
	char last_host[128]{};
	char last_proxy_url[512]{};
	int last_port = 0;
	int last_connect_result = 0;
	int last_error = 0;
	std::uint64_t bytes_sent = 0;
	std::uint64_t bytes_received = 0;
	unsigned int last_sent_opcode = 0;
	unsigned int last_recv_opcode = 0;
#if defined(__EMSCRIPTEN__)
	std::uint64_t wasm_message_callbacks = 0;
	std::uint64_t wasm_select_post_attempts = 0;
	std::uint64_t wasm_select_post_success = 0;
	unsigned int wasm_last_select_event = 0;
	unsigned int wasm_async_message = 0;
	unsigned int wasm_async_events = 0;
	unsigned int wasm_recv_buffered = 0;
	unsigned int wasm_read_notification_pending = 0;
#endif
};

WydSocketDebugState g_wyd_socket_debug;

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
constexpr unsigned int kWydCompareIngressProtocolVersion = 1;

struct WydCompareIngressState
{
	bool enabled = false;
	bool observationValid = false;
	bool pending = false;
	bool active = false;
	unsigned int generation = 1;
	unsigned int observedSocket = 0;
	unsigned int observedAvailable = 0;
	unsigned int observedCapacity = 0;
	unsigned int armGeneration = 0;
	unsigned int armSocket = 0;
	unsigned long long frameId = 0;
	unsigned int availableAtArm = 0;
	unsigned int capacityAtArm = 0;
	unsigned int quotaBytes = 0;
	unsigned int consumedBytes = 0;
	unsigned int remainingBytes = 0;
};

WydCompareIngressState g_wyd_compare_ingress;

unsigned int WydCompareIngressAdvanceGeneration()
{
	++g_wyd_compare_ingress.generation;
	if (g_wyd_compare_ingress.generation == 0)
		g_wyd_compare_ingress.generation = 1;
	return g_wyd_compare_ingress.generation;
}

CPSock* WydCompareIngressSocket()
{
	if (g_pSocketManager && g_pSocketManager->Sock)
		return g_pSocketManager;
	if (g_LoginSocket && g_LoginSocket->Sock)
		return g_LoginSocket;
	return nullptr;
}

unsigned int WydCompareIngressCapacity(const CPSock* socket)
{
	if (!socket || socket->nRecvPosition < 0 ||
		socket->nRecvPosition >= RECV_BUFFER_SIZE)
	{
		return 0;
	}
	return static_cast<unsigned int>(
		RECV_BUFFER_SIZE - socket->nRecvPosition);
}

int WydCompareIngressReadLimit(unsigned int socket, int requested)
{
	if (!g_wyd_compare_ingress.enabled)
		return requested;
	if (!g_wyd_compare_ingress.active || requested <= 0 ||
		socket != g_wyd_compare_ingress.armSocket ||
		g_wyd_compare_ingress.remainingBytes == 0)
	{
		return 0;
	}

	const unsigned int boundedRequested =
		static_cast<unsigned int>(requested);
	const unsigned int allowed =
		boundedRequested < g_wyd_compare_ingress.remainingBytes
			? boundedRequested
			: g_wyd_compare_ingress.remainingBytes;
	return static_cast<int>(allowed);
}

void WydCompareIngressRecordRead(unsigned int socket, int received)
{
	if (!g_wyd_compare_ingress.enabled ||
		!g_wyd_compare_ingress.active ||
		received <= 0 ||
		socket != g_wyd_compare_ingress.armSocket)
	{
		return;
	}

	const unsigned int consumed = static_cast<unsigned int>(received);
	g_wyd_compare_ingress.consumedBytes += consumed;
	g_wyd_compare_ingress.remainingBytes =
		consumed < g_wyd_compare_ingress.remainingBytes
			? g_wyd_compare_ingress.remainingBytes - consumed
			: 0;
	g_wyd_compare_ingress.observationValid = false;
}

bool WydCompareIngressMayNotifyRead(unsigned int socket)
{
	return !g_wyd_compare_ingress.enabled ||
		(g_wyd_compare_ingress.active &&
		 socket == g_wyd_compare_ingress.armSocket &&
		 g_wyd_compare_ingress.remainingBytes != 0);
}
#endif

void WydSocketRecordConnectAttempt(const char* host, int port)
{
	std::snprintf(g_wyd_socket_debug.last_host, sizeof(g_wyd_socket_debug.last_host), "%s", host ? host : "");
	g_wyd_socket_debug.last_port = port;
	g_wyd_socket_debug.last_connect_result = 0;
	g_wyd_socket_debug.last_error = 0;
}

void WydSocketRecordSentOpcode(char* msg, int size)
{
	if (msg && size >= static_cast<int>(sizeof(MSG_STANDARD)))
		g_wyd_socket_debug.last_sent_opcode = reinterpret_cast<MSG_STANDARD*>(msg)->Type;
}

#if defined(__EMSCRIPTEN__)
struct WydWasmSocket
{
	EMSCRIPTEN_WEBSOCKET_T handle = 0;
	bool open = false;
	bool closed = false;
	int error = 0;
	HWND async_window = nullptr;
	unsigned int async_message = 0;
	long async_events = 0;
	bool connect_notified = false;
	bool read_notification_pending = false;
	bool close_notified = false;
	std::deque<unsigned char> recv_buffer;
	std::vector<unsigned char> pending_send;
};

std::map<unsigned int, WydWasmSocket> g_wasm_sockets;

bool WydWasmPostSelectEvent(WydWasmSocket& sock, long event, int error)
{
	++g_wyd_socket_debug.wasm_select_post_attempts;
	g_wyd_socket_debug.wasm_last_select_event = static_cast<unsigned int>(event);
	if (!sock.async_window || !sock.async_message || (sock.async_events & event) == 0)
		return false;

	const bool posted = PostMessageA(
		sock.async_window,
		sock.async_message,
		static_cast<WPARAM>(sock.handle),
		static_cast<LPARAM>(WSAMAKESELECTREPLY(event, error))) != FALSE;
	if (posted)
		++g_wyd_socket_debug.wasm_select_post_success;
	return posted;
}

void WydWasmNotifyConnect(WydWasmSocket& sock, int error)
{
	if (sock.connect_notified)
		return;

	if (WydWasmPostSelectEvent(sock, FD_CONNECT, error))
		sock.connect_notified = true;
}

void WydWasmNotifyRead(WydWasmSocket& sock)
{
	if (sock.read_notification_pending || sock.recv_buffer.empty())
		return;
#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	if (!WydCompareIngressMayNotifyRead(
		static_cast<unsigned int>(sock.handle)))
	{
		return;
	}
#endif

	if (WydWasmPostSelectEvent(sock, FD_READ, 0))
		sock.read_notification_pending = true;
}

void WydWasmNotifyClose(WydWasmSocket& sock, int error)
{
	if (sock.close_notified)
		return;

	if (WydWasmPostSelectEvent(sock, FD_CLOSE, error))
		sock.close_notified = true;
}

std::string WydUrlEncode(const char* text)
{
	static const char* hex = "0123456789ABCDEF";
	std::string out;
	for (const unsigned char ch : std::string(text ? text : ""))
	{
		if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
			ch == '-' || ch == '_' || ch == '.' || ch == '~')
		{
			out.push_back(static_cast<char>(ch));
		}
		else
		{
			out.push_back('%');
			out.push_back(hex[(ch >> 4) & 0xF]);
			out.push_back(hex[ch & 0xF]);
		}
	}
	return out;
}

std::string WydReadSocketProxyUrl()
{
	char* ptr = reinterpret_cast<char*>(EM_ASM_PTR({
		const params = new URLSearchParams(globalThis.location ? globalThis.location.search : '');
		const moduleObj = typeof Module !== 'undefined' ? Module : {};
		const value = moduleObj.wydSocketProxyUrl || params.get('socketProxy') || 'ws://127.0.0.1:8282/';
		const len = lengthBytesUTF8(value) + 1;
		const ptr = _malloc(len);
		stringToUTF8(value, ptr, len);
		return ptr;
	}));
	std::string value = ptr ? ptr : "";
	if (ptr) std::free(ptr);
	return value.empty() ? "ws://127.0.0.1:8282/" : value;
}

void WydWasmFlushPending(WydWasmSocket& sock)
{
	if (!sock.open || sock.pending_send.empty()) return;
	const EMSCRIPTEN_RESULT result = emscripten_websocket_send_binary(
		sock.handle,
		sock.pending_send.data(),
		static_cast<std::uint32_t>(sock.pending_send.size()));
	if (result < 0)
	{
		sock.error = static_cast<int>(result);
		g_wyd_socket_debug.last_error = static_cast<int>(result);
		return;
	}
	g_wyd_socket_debug.bytes_sent += sock.pending_send.size();
	sock.pending_send.clear();
}

bool WydWasmOnOpen(int, const EmscriptenWebSocketOpenEvent* event, void*)
{
	auto it = g_wasm_sockets.find(static_cast<unsigned int>(event->socket));
	if (it == g_wasm_sockets.end()) return true;
	it->second.open = true;
	g_wyd_socket_debug.last_connect_result = 1;
	WydWasmFlushPending(it->second);
	WydWasmNotifyConnect(it->second, 0);
	return true;
}

bool WydWasmOnMessage(int, const EmscriptenWebSocketMessageEvent* event, void*)
{
	auto it = g_wasm_sockets.find(static_cast<unsigned int>(event->socket));
	if (it == g_wasm_sockets.end() || event->isText) return true;
	++g_wyd_socket_debug.wasm_message_callbacks;
	for (std::uint32_t i = 0; i < event->numBytes; ++i)
		it->second.recv_buffer.push_back(event->data[i]);
	g_wyd_socket_debug.bytes_received += event->numBytes;
#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	g_wyd_compare_ingress.observationValid = false;
#endif
	g_wyd_socket_debug.wasm_recv_buffered =
		static_cast<unsigned int>(it->second.recv_buffer.size());
	WydWasmNotifyRead(it->second);
	g_wyd_socket_debug.wasm_read_notification_pending =
		it->second.read_notification_pending ? 1u : 0u;
	return true;
}

bool WydWasmOnError(int, const EmscriptenWebSocketErrorEvent* event, void*)
{
	auto it = g_wasm_sockets.find(static_cast<unsigned int>(event->socket));
	if (it != g_wasm_sockets.end())
	{
		it->second.error = -1;
		g_wyd_socket_debug.last_connect_result = -1;
		g_wyd_socket_debug.last_error = -1;
		if (it->second.open)
			WydWasmNotifyClose(it->second, 1);
		else
			WydWasmNotifyConnect(it->second, 1);
	}
	return true;
}

bool WydWasmOnClose(int, const EmscriptenWebSocketCloseEvent* event, void*)
{
	auto it = g_wasm_sockets.find(static_cast<unsigned int>(event->socket));
	if (it != g_wasm_sockets.end())
	{
		const bool was_open = it->second.open;
		it->second.closed = true;
		it->second.open = false;
		if (!was_open)
			g_wyd_socket_debug.last_connect_result = -1;
		g_wyd_socket_debug.last_error = event->code;
		if (!was_open)
			WydWasmNotifyConnect(it->second, 1);
		WydWasmNotifyClose(it->second, event->code == 1000 ? 0 : 1);
	}
	return true;
}

unsigned int WydSocketOpenForClient(const char* host, int port)
{
	if (!emscripten_websocket_is_supported())
	{
		g_wyd_socket_debug.last_error = -1000;
		return 0;
	}

	std::string url = WydReadSocketProxyUrl();
	url += (url.find('?') == std::string::npos) ? '?' : '&';
	url += "host=" + WydUrlEncode(host);
	url += "&port=" + std::to_string(port);
	std::snprintf(g_wyd_socket_debug.last_proxy_url, sizeof(g_wyd_socket_debug.last_proxy_url), "%s", url.c_str());

	EmscriptenWebSocketCreateAttributes attrs;
	emscripten_websocket_init_create_attributes(&attrs);
	attrs.url = url.c_str();
	attrs.protocols = nullptr;
	attrs.createOnMainThread = true;

	EMSCRIPTEN_WEBSOCKET_T handle = emscripten_websocket_new(&attrs);
	if (handle <= 0)
	{
		g_wyd_socket_debug.last_error = handle;
		return 0;
	}

	WydWasmSocket sock;
	sock.handle = handle;
	g_wasm_sockets[static_cast<unsigned int>(handle)] = sock;
	emscripten_websocket_set_onopen_callback(handle, nullptr, WydWasmOnOpen);
	emscripten_websocket_set_onmessage_callback(handle, nullptr, WydWasmOnMessage);
	emscripten_websocket_set_onerror_callback(handle, nullptr, WydWasmOnError);
	emscripten_websocket_set_onclose_callback(handle, nullptr, WydWasmOnClose);
	g_wyd_socket_debug.last_connect_result = 2;
	return static_cast<unsigned int>(handle);
}

int WydSocketSendBytes(unsigned int sock, const char* data, int len)
{
	auto it = g_wasm_sockets.find(sock);
	if (it == g_wasm_sockets.end() || !data || len < 0) return -1;
	if (len == 0) return 0;
	WydWasmSocket& wasm_sock = it->second;
	if (!wasm_sock.open)
	{
		wasm_sock.pending_send.insert(wasm_sock.pending_send.end(), data, data + len);
		return len;
	}
	WydWasmFlushPending(wasm_sock);
	const EMSCRIPTEN_RESULT result = emscripten_websocket_send_binary(
		wasm_sock.handle,
		const_cast<char*>(data),
		static_cast<std::uint32_t>(len));
	if (result < 0)
	{
		wasm_sock.error = static_cast<int>(result);
		g_wyd_socket_debug.last_error = static_cast<int>(result);
		return -1;
	}
	g_wyd_socket_debug.bytes_sent += len;
	return len;
}

int WydSocketRecvBytes(unsigned int sock, char* data, int len)
{
	auto it = g_wasm_sockets.find(sock);
	if (it == g_wasm_sockets.end() || !data || len < 0) return -1;
	WydWasmSocket& wasm_sock = it->second;
	wasm_sock.read_notification_pending = false;
	if (wasm_sock.recv_buffer.empty())
		return (wasm_sock.closed || wasm_sock.error) ? -1 : 0;

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	const int readLimit = WydCompareIngressReadLimit(sock, len);
	if (readLimit <= 0)
	{
		g_wyd_socket_debug.wasm_read_notification_pending = 0;
		return 0;
	}
#else
	const int readLimit = len;
#endif
	const int take = std::min<int>(
		readLimit,
		static_cast<int>(wasm_sock.recv_buffer.size()));
	for (int i = 0; i < take; ++i)
	{
		data[i] = static_cast<char>(wasm_sock.recv_buffer.front());
		wasm_sock.recv_buffer.pop_front();
	}
#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	WydCompareIngressRecordRead(sock, take);
#endif
	g_wyd_socket_debug.wasm_recv_buffered =
		static_cast<unsigned int>(wasm_sock.recv_buffer.size());
	WydWasmNotifyRead(wasm_sock);
	g_wyd_socket_debug.wasm_read_notification_pending =
		wasm_sock.read_notification_pending ? 1u : 0u;
	return take;
}

void WydSocketCloseHandle(unsigned int sock)
{
	auto it = g_wasm_sockets.find(sock);
	if (it == g_wasm_sockets.end()) return;
	it->second.async_events = 0;
	it->second.async_window = nullptr;
	it->second.async_message = 0;
	emscripten_websocket_close(it->second.handle, 1000, "close");
	emscripten_websocket_delete(it->second.handle);
	g_wasm_sockets.erase(it);
}

int WydWasmSocketAsyncSelect(
	SOCKET socket,
	HWND window,
	unsigned int message,
	long events)
{
	auto it = g_wasm_sockets.find(static_cast<unsigned int>(socket));
	if (it == g_wasm_sockets.end())
		return SOCKET_ERROR;

	WydWasmSocket& sock = it->second;
	sock.async_window = window;
	sock.async_message = message;
	sock.async_events = events;
	sock.read_notification_pending = false;
	g_wyd_socket_debug.wasm_async_message = message;
	g_wyd_socket_debug.wasm_async_events = static_cast<unsigned int>(events);
	g_wyd_socket_debug.wasm_read_notification_pending = 0;

	if (events == 0)
		return 0;

	if (sock.open)
		WydWasmNotifyConnect(sock, 0);
	else if (sock.closed || sock.error)
		WydWasmNotifyConnect(sock, 1);
	WydWasmNotifyRead(sock);
	if (sock.closed || sock.error)
		WydWasmNotifyClose(sock, sock.error ? 1 : 0);
	return 0;
}

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
unsigned int WydCompareIngressRawAvailable(unsigned int socket)
{
	const auto it = g_wasm_sockets.find(socket);
	if (it == g_wasm_sockets.end())
		return 0;
	const size_t available = it->second.recv_buffer.size();
	return available > (std::numeric_limits<unsigned int>::max)()
		? (std::numeric_limits<unsigned int>::max)()
		: static_cast<unsigned int>(available);
}
#endif
#else
unsigned int WydSocketOpenForClient(const char* host, int port)
{
	sockaddr_in InAddr;
	memset((char*)&InAddr, 0, sizeof(InAddr));
	InAddr.sin_addr.S_un.S_addr = inet_addr(host);
	InAddr.sin_family = AF_INET;
	InAddr.sin_port = htons(port);

	SOCKET tSock = socket(2, 1, 0);
	if (tSock == -1)
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		return 0;
	}

	if (connect(tSock, (const struct sockaddr*)&InAddr, 16) < 0)
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		closesocket(tSock);
		return 0;
	}

	g_wyd_socket_debug.last_connect_result = 1;
	return static_cast<unsigned int>(tSock);
}

int WydSocketSendBytes(unsigned int sock, const char* data, int len)
{
	const int sent = send(static_cast<SOCKET>(sock), data, len, 0);
	if (sent > 0) g_wyd_socket_debug.bytes_sent += sent;
	return sent;
}

int WydSocketRecvBytes(unsigned int sock, char* data, int len)
{
#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	const int readLimit = WydCompareIngressReadLimit(sock, len);
	if (readLimit <= 0)
		return 0;
#else
	const int readLimit = len;
#endif
	const int received =
		recv(static_cast<SOCKET>(sock), data, readLimit, 0);
	if (received > 0) g_wyd_socket_debug.bytes_received += received;
#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
	WydCompareIngressRecordRead(sock, received);
#endif
	return received;
}

void WydSocketCloseHandle(unsigned int sock)
{
	closesocket(static_cast<SOCKET>(sock));
}

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
unsigned int WydCompareIngressRawAvailable(unsigned int socket)
{
	u_long available = 0;
	if (!socket ||
		ioctlsocket(static_cast<SOCKET>(socket), FIONREAD, &available) ==
			SOCKET_ERROR)
	{
		return 0;
	}
	return static_cast<unsigned int>(available);
}
#endif
#endif

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
void WydCompareIngressObserve(
	unsigned int& socket,
	unsigned int& available,
	unsigned int& capacity)
{
	CPSock* owner = WydCompareIngressSocket();
	socket = owner ? owner->Sock : 0;
	available = socket ? WydCompareIngressRawAvailable(socket) : 0;
	capacity = WydCompareIngressCapacity(owner);

	if (!g_wyd_compare_ingress.observationValid)
	{
		if (g_wyd_compare_ingress.observedSocket != socket ||
			g_wyd_compare_ingress.observedAvailable != available ||
			g_wyd_compare_ingress.observedCapacity != capacity)
		{
			WydCompareIngressAdvanceGeneration();
		}
		g_wyd_compare_ingress.observationValid = true;
	}
	else if (g_wyd_compare_ingress.observedSocket != socket ||
		g_wyd_compare_ingress.observedAvailable != available ||
		g_wyd_compare_ingress.observedCapacity != capacity)
	{
		WydCompareIngressAdvanceGeneration();
	}

	g_wyd_compare_ingress.observedSocket = socket;
	g_wyd_compare_ingress.observedAvailable = available;
	g_wyd_compare_ingress.observedCapacity = capacity;
}

void WydCompareIngressFillStatus(
	WydCompareNetworkIngressStatus& status)
{
	unsigned int socket = 0;
	unsigned int available = 0;
	unsigned int capacity = 0;
	WydCompareIngressObserve(socket, available, capacity);
	status.protocolVersion = kWydCompareIngressProtocolVersion;
	status.generation = g_wyd_compare_ingress.generation;
	status.frameId = g_wyd_compare_ingress.frameId;
	status.armGeneration = g_wyd_compare_ingress.armGeneration;
	status.availableBytes = available;
	status.capacityBytes = capacity;
	status.availableAtArm = g_wyd_compare_ingress.availableAtArm;
	status.capacityAtArm = g_wyd_compare_ingress.capacityAtArm;
	status.quotaBytes = g_wyd_compare_ingress.quotaBytes;
	status.consumedBytes = g_wyd_compare_ingress.consumedBytes;
	status.remainingBytes = g_wyd_compare_ingress.remainingBytes;
	status.armed =
		g_wyd_compare_ingress.pending || g_wyd_compare_ingress.active;
	status.active = g_wyd_compare_ingress.active;
}
#endif
}

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
void WydCompareNetworkIngressEnable()
{
	if (g_wyd_compare_ingress.enabled)
		return;
	g_wyd_compare_ingress = WydCompareIngressState{};
	g_wyd_compare_ingress.enabled = true;
}

bool WydCompareNetworkIngressQuery(
	unsigned long long,
	WydCompareNetworkIngressStatus* status)
{
	if (!status)
		return false;
	WydCompareNetworkIngressEnable();
	WydCompareIngressFillStatus(*status);
	return true;
}

int WydCompareNetworkIngressArm(
	unsigned long long frameId,
	unsigned int expectedGeneration,
	unsigned int quotaBytes)
{
	WydCompareNetworkIngressEnable();
	if (g_wyd_compare_ingress.active ||
		(g_wyd_compare_ingress.pending &&
		 g_wyd_compare_ingress.frameId != frameId))
	{
		return WYD_COMPARE_INGRESS_ARM_BUSY;
	}

	WydCompareNetworkIngressStatus status{};
	WydCompareIngressFillStatus(status);
	if (status.generation != expectedGeneration)
		return WYD_COMPARE_INGRESS_ARM_STALE;
	if (quotaBytes > status.availableBytes ||
		quotaBytes > status.capacityBytes)
	{
		return WYD_COMPARE_INGRESS_ARM_QUOTA_EXCEEDED;
	}

	g_wyd_compare_ingress.pending = true;
	g_wyd_compare_ingress.active = false;
	g_wyd_compare_ingress.armGeneration = expectedGeneration;
	g_wyd_compare_ingress.armSocket =
		g_wyd_compare_ingress.observedSocket;
	g_wyd_compare_ingress.frameId = frameId;
	g_wyd_compare_ingress.availableAtArm = status.availableBytes;
	g_wyd_compare_ingress.capacityAtArm = status.capacityBytes;
	g_wyd_compare_ingress.quotaBytes = quotaBytes;
	g_wyd_compare_ingress.consumedBytes = 0;
	g_wyd_compare_ingress.remainingBytes = quotaBytes;
	return WYD_COMPARE_INGRESS_ARMED;
}

bool WydCompareNetworkIngressHasPendingFrame(
	unsigned long long frameId)
{
	return g_wyd_compare_ingress.enabled &&
		g_wyd_compare_ingress.pending &&
		!g_wyd_compare_ingress.active &&
		g_wyd_compare_ingress.frameId == frameId;
}

bool WydCompareNetworkIngressBeginFrame(
	unsigned long long frameId)
{
	if (!WydCompareNetworkIngressHasPendingFrame(frameId))
		return false;

	unsigned int socket = 0;
	unsigned int available = 0;
	unsigned int capacity = 0;
	WydCompareIngressObserve(socket, available, capacity);
	if (socket != g_wyd_compare_ingress.armSocket ||
		available < g_wyd_compare_ingress.quotaBytes ||
		capacity < g_wyd_compare_ingress.quotaBytes)
	{
		return false;
	}

	g_wyd_compare_ingress.pending = false;
	g_wyd_compare_ingress.active = true;
	g_wyd_compare_ingress.remainingBytes =
		g_wyd_compare_ingress.quotaBytes;

	if (g_wyd_compare_ingress.remainingBytes == 0 ||
		g_wyd_compare_ingress.armSocket == 0)
	{
		return true;
	}

#if defined(__EMSCRIPTEN__)
	auto it = g_wasm_sockets.find(g_wyd_compare_ingress.armSocket);
	if (it != g_wasm_sockets.end())
		WydWasmNotifyRead(it->second);
#else
	CPSock* owner = WydCompareIngressSocket();
	const UINT message =
		owner == g_LoginSocket ? WM_USER + 1 : WM_USER + 100;
	if (owner && hWndMain)
	{
		PostMessageA(
			hWndMain,
			message,
			static_cast<WPARAM>(owner->Sock),
			static_cast<LPARAM>(WSAMAKESELECTREPLY(FD_READ, 0)));
	}
#endif
	return true;
}

bool WydCompareNetworkIngressEndFrame(
	unsigned long long frameId)
{
	if (!g_wyd_compare_ingress.enabled ||
		!g_wyd_compare_ingress.active ||
		g_wyd_compare_ingress.frameId != frameId)
	{
		return false;
	}
	g_wyd_compare_ingress.active = false;
	g_wyd_compare_ingress.pending = false;
	return true;
}

void WydCompareNetworkIngressCancel()
{
	if (!g_wyd_compare_ingress.enabled)
		return;
	g_wyd_compare_ingress.pending = false;
	g_wyd_compare_ingress.active = false;
	g_wyd_compare_ingress.armGeneration = 0;
	g_wyd_compare_ingress.armSocket = 0;
	g_wyd_compare_ingress.frameId = 0;
	g_wyd_compare_ingress.availableAtArm = 0;
	g_wyd_compare_ingress.capacityAtArm = 0;
	g_wyd_compare_ingress.quotaBytes = 0;
	g_wyd_compare_ingress.consumedBytes = 0;
	g_wyd_compare_ingress.remainingBytes = 0;
}
#endif

#if defined(__EMSCRIPTEN__)
extern "C" int wyd_wasm_socket_async_select(
	SOCKET socket,
	HWND window,
	unsigned int message,
	long events)
{
	return WydWasmSocketAsyncSelect(socket, window, message, events);
}

#if defined(OPENWYD_COMPARE_INGRESS_BARRIER)
namespace
{
	WydCompareNetworkIngressStatus g_wyd_compare_ingress_export_status{};

	unsigned long long WydCompareIngressFrameFromParts(
		unsigned int low,
		unsigned int high)
	{
		return (static_cast<unsigned long long>(high) << 32) |
			static_cast<unsigned long long>(low);
	}
}

extern "C" unsigned int wyd_socket_compare_ingress_protocol_version()
{
	return kWydCompareIngressProtocolVersion;
}

extern "C" int wyd_socket_compare_ingress_status(
	unsigned int frameLow,
	unsigned int frameHigh)
{
	return WydCompareNetworkIngressQuery(
		WydCompareIngressFrameFromParts(frameLow, frameHigh),
		&g_wyd_compare_ingress_export_status) ? 1 : 0;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_generation()
{
	return g_wyd_compare_ingress_export_status.generation;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_available()
{
	return g_wyd_compare_ingress_export_status.availableBytes;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_capacity()
{
	return g_wyd_compare_ingress_export_status.capacityBytes;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_armed()
{
	return g_wyd_compare_ingress_export_status.armed ? 1u : 0u;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_active()
{
	return g_wyd_compare_ingress_export_status.active ? 1u : 0u;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_frame_low()
{
	return static_cast<unsigned int>(
		g_wyd_compare_ingress_export_status.frameId & 0xFFFFFFFFull);
}

extern "C" unsigned int wyd_socket_compare_ingress_status_frame_high()
{
	return static_cast<unsigned int>(
		(g_wyd_compare_ingress_export_status.frameId >> 32) &
		0xFFFFFFFFull);
}

extern "C" unsigned int wyd_socket_compare_ingress_status_arm_generation()
{
	return g_wyd_compare_ingress_export_status.armGeneration;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_available_at_arm()
{
	return g_wyd_compare_ingress_export_status.availableAtArm;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_capacity_at_arm()
{
	return g_wyd_compare_ingress_export_status.capacityAtArm;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_quota()
{
	return g_wyd_compare_ingress_export_status.quotaBytes;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_consumed()
{
	return g_wyd_compare_ingress_export_status.consumedBytes;
}

extern "C" unsigned int wyd_socket_compare_ingress_status_remaining()
{
	return g_wyd_compare_ingress_export_status.remainingBytes;
}

extern "C" int wyd_socket_compare_ingress_arm(
	unsigned int frameLow,
	unsigned int frameHigh,
	unsigned int expectedGeneration,
	unsigned int quotaBytes)
{
	return WydCompareNetworkIngressArm(
		WydCompareIngressFrameFromParts(frameLow, frameHigh),
		expectedGeneration,
		quotaBytes);
}

extern "C" int wyd_socket_compare_ingress_begin(
	unsigned int frameLow,
	unsigned int frameHigh)
{
	return WydCompareNetworkIngressBeginFrame(
		WydCompareIngressFrameFromParts(frameLow, frameHigh)) ? 1 : 0;
}

extern "C" int wyd_socket_compare_ingress_end(
	unsigned int frameLow,
	unsigned int frameHigh)
{
	return WydCompareNetworkIngressEndFrame(
		WydCompareIngressFrameFromParts(frameLow, frameHigh)) ? 1 : 0;
}
#endif
#endif

unsigned char pKeyWord[512] = {
	0x84, 0x87, 0x37, 0xd7, 0xea, 0x79, 0x91, 0x7d, 0x4b, 0x4b, 0x85, 0x7d, 0x87, 0x81, 0x91, 0x7c, 0x0f, 0x73, 0x91, 0x91, 0x87, 0x7d, 0x0d, 0x7d, 0x86, 0x8f, 0x73, 0x0f, 0xe1, 0xdd, 0x85, 0x7d,
	0x05, 0x7d, 0x85, 0x83, 0x87, 0x9c, 0x85, 0x33, 0x0d, 0xe2, 0x87, 0x19, 0x0f, 0x79, 0x85, 0x86, 0x37, 0x7d, 0xd7, 0xdd, 0xe9, 0x7d, 0xd7, 0x7d, 0x85, 0x79, 0x05, 0x7d, 0x0f, 0xe1, 0x87, 0x7e,
	0x23, 0x87, 0xf5, 0x79, 0x5f, 0xe3, 0x4b, 0x83, 0xa3, 0xa2, 0xae, 0x0e, 0x14, 0x7d, 0xde, 0x7e, 0x85, 0x7a, 0x85, 0xaf, 0xcd, 0x7d, 0x87, 0xa5, 0x87, 0x7d, 0xe1, 0x7d, 0x88, 0x7d, 0x15, 0x91,
	0x23, 0x7d, 0x87, 0x7c, 0x0d, 0x7a, 0x85, 0x87, 0x17, 0x7c, 0x85, 0x7d, 0xac, 0x80, 0xbb, 0x79, 0x84, 0x9b, 0x5b, 0xa5, 0xd7, 0x8f, 0x05, 0x0f, 0x85, 0x7e, 0x85, 0x80, 0x85, 0x98, 0xf5, 0x9d,
	0xa3, 0x1a, 0x0d, 0x19, 0x87, 0x7c, 0x85, 0x7d, 0x84, 0x7d, 0x85, 0x7e, 0xe7, 0x97, 0x0d, 0x0f, 0x85, 0x7b, 0xea, 0x7d, 0xad, 0x80, 0xad, 0x7d, 0xb7, 0xaf, 0x0d, 0x7d, 0xe9, 0x3d, 0x85, 0x7d,
	0x87, 0xb7, 0x23, 0x7d, 0xe7, 0xb7, 0xa3, 0x0c, 0x87, 0x7e, 0x85, 0xa5, 0x7d, 0x76, 0x35, 0xb9, 0x0d, 0x6f, 0x23, 0x7d, 0x87, 0x9b, 0x85, 0x0c, 0xe1, 0xa1, 0x0d, 0x7f, 0x87, 0x7d, 0x84, 0x7a,
	0x84, 0x7b, 0xe1, 0x86, 0xe8, 0x6f, 0xd1, 0x79, 0x85, 0x19, 0x53, 0x95, 0xc3, 0x47, 0x19, 0x7d, 0xe7, 0x0c, 0x37, 0x7c, 0x23, 0x7d, 0x85, 0x7d, 0x4b, 0x79, 0x21, 0xa5, 0x87, 0x7d, 0x19, 0x7d,
	0x0d, 0x7d, 0x15, 0x91, 0x23, 0x7d, 0x87, 0x7c, 0x85, 0x7a, 0x85, 0xaf, 0xcd, 0x7d, 0x87, 0x7d, 0xe9, 0x3d, 0x85, 0x7d, 0x15, 0x79, 0x85, 0x7d, 0xc1, 0x7b, 0xea, 0x7d, 0xb7, 0x7d, 0x85, 0x7d,
	0x85, 0x7d, 0x0d, 0x7d, 0xe9, 0x73, 0x85, 0x79, 0x05, 0x7d, 0xd7, 0x7d, 0x85, 0xe1, 0xb9, 0xe1, 0x0f, 0x65, 0x85, 0x86, 0x2d, 0x7d, 0xd7, 0xdd, 0xa3, 0x8e, 0xe6, 0x7d, 0xde, 0x7e, 0xae, 0x0e,
	0x0f, 0xe1, 0x89, 0x7e, 0x23, 0x7d, 0xf5, 0x79, 0x23, 0xe1, 0x4b, 0x83, 0x0c, 0x0f, 0x85, 0x7b, 0x85, 0x7e, 0x8f, 0x80, 0x85, 0x98, 0xf5, 0x7a, 0x85, 0x1a, 0x0d, 0xe1, 0x0f, 0x7c, 0x89, 0x0c,
	0x85, 0x0b, 0x23, 0x69, 0x87, 0x7b, 0x23, 0x0c, 0x1f, 0xb7, 0x21, 0x7a, 0x88, 0x7e, 0x8f, 0xa5, 0x7d, 0x80, 0xb7, 0xb9, 0x18, 0xbf, 0x4b, 0x19, 0x85, 0xa5, 0x91, 0x80, 0x87, 0x81, 0x87, 0x7c,
	0x0f, 0x73, 0x91, 0x91, 0x84, 0x87, 0x37, 0xd7, 0x86, 0x79, 0xe1, 0xdd, 0x85, 0x7a, 0x73, 0x9b, 0x05, 0x7d, 0x0d, 0x83, 0x87, 0x9c, 0x85, 0x33, 0x87, 0x7d, 0x85, 0x0f, 0x87, 0x7d, 0x0d, 0x7d,
	0xf6, 0x7e, 0x87, 0x7d, 0x88, 0x19, 0x89, 0xf5, 0xd1, 0xdd, 0x85, 0x7d, 0x8b, 0xc3, 0xea, 0x7a, 0xd7, 0xb0, 0x0d, 0x7d, 0x87, 0xa5, 0x87, 0x7c, 0x73, 0x7e, 0x7d, 0x86, 0x87, 0x23, 0x85, 0x10,
	0xd7, 0xdf, 0xed, 0xa5, 0xe1, 0x7a, 0x85, 0x23, 0xea, 0x7e, 0x85, 0x98, 0xad, 0x79, 0x86, 0x7d, 0x85, 0x7d, 0xd7, 0x7d, 0xe1, 0x7a, 0xf5, 0x7d, 0x85, 0xb0, 0x2b, 0x37, 0xe1, 0x7a, 0x87, 0x79,
	0x84, 0x7d, 0x73, 0x73, 0x87, 0x7d, 0x23, 0x7d, 0xe9, 0x7d, 0x85, 0x7e, 0x02, 0x7d, 0xdd, 0x2d, 0x87, 0x79, 0xe7, 0x79, 0xad, 0x7c, 0x23, 0xda, 0x87, 0x0d, 0x0d, 0x7b, 0xe7, 0x79, 0x9b, 0x7d,
	0xd7, 0x8f, 0x05, 0x7d, 0x0d, 0x34, 0x8f, 0x7d, 0xad, 0x87, 0xe9, 0x7c, 0x85, 0x80, 0x85, 0x79, 0x8a, 0xc3, 0xe7, 0xa5, 0xe8, 0x6b, 0x0d, 0x74, 0x10, 0x73, 0x33, 0x17, 0x0d, 0x37, 0x21, 0x19
};

CPSock::CPSock()
{
	Sock = NULL;
	Init = 0;
	pSendBuffer = (char*)malloc(SEND_BUFFER_SIZE);
	pRecvBuffer = (char*)malloc(RECV_BUFFER_SIZE);

	memset(pSendBuffer, 0, SEND_BUFFER_SIZE);
	memset(pRecvBuffer, 0, RECV_BUFFER_SIZE);

	nSendPosition = 0;
	nSentPosition = 0;
	nRecvPosition = 0;
	nProcPosition = 0;
	memset(SendQueue, 0, MAX_KEYWORD_QUEUE);
	memset(RecvQueue, 0, MAX_KEYWORD_QUEUE);
	SendCount = 0;
	RecvCount = 0;
	ErrCount = 0;
}

CPSock::~CPSock()
{
	if (pSendBuffer)
	{
		free(pSendBuffer);
		pSendBuffer = NULL;
	}
	if (pRecvBuffer)
	{
		free(pRecvBuffer);
		pRecvBuffer = NULL;
	}
}

bool CPSock::WSAInitialize()
{
	WSAData WSAData;

	return WSAStartup(MAKEWORD(1, 1), &WSAData) == 0;
}

unsigned int CPSock::StartListen(HWND hWnd, int ip, int port, int WSA)
{
	sockaddr_in local_sin;
	memset((char*)&local_sin, 0, sizeof(local_sin));

	char Temp[256];
	memset(Temp, 0, sizeof(Temp));

	SOCKET tSock = socket(2, 1, 0);
	
	if (tSock == -1)
	{
		MessageBoxA(hWnd, "Initialize socket fail", "ERROR", 0);
		return 0;
	}

	gethostname(Temp, 256);
	local_sin.sin_family = AF_INET;
	local_sin.sin_addr.S_un.S_addr = ip;
	local_sin.sin_port = htons(port);

	if (bind(tSock, (const struct sockaddr*) & local_sin, 16) == -1)
	{
		MessageBoxA(hWnd, "Binding fail", "ERROR", 0);
		closesocket(tSock);
		return 0;
	}
	else if (listen(tSock, 8) >= 0)
	{
		if (WSAAsyncSelect(tSock, hWnd, WSA, 8) <= 0)
		{
			Sock = tSock;
			return tSock;
		}
		else
		{
			MessageBoxA(hWnd, "WSAAsyncSelect fail", "ERROR", 0);
			closesocket(tSock);
			return 0;
		}
	}
	else
	{
		MessageBoxA(hWnd, "Listen fail", "ERROR", 0);
		closesocket(tSock);
		return 0;
	}

	return 1;
}

unsigned int CPSock::ConnectServer(char* HostAddr, int Port, int ip, int WSA)
{
#if defined(OPENWYD_COMPARE) && defined(_DEBUG) && !defined(__EMSCRIPTEN__)
	char compareHost[256]{};
	OpenWydCompareResolveServerEndpoint(
		HostAddr,
		Port,
		compareHost,
		static_cast<unsigned int>(sizeof(compareHost)),
		&Port);
	HostAddr = compareHost;
#endif

	WydSocketRecordConnectAttempt(HostAddr, Port);

#if defined(__EMSCRIPTEN__)
	(void)ip;

	nSendPosition = 0;
	nSentPosition = 0;
	nRecvPosition = 0;
	nProcPosition = 0;

	if (Sock)
		CloseSocket();

	unsigned int tSock = WydSocketOpenForClient(HostAddr, Port);
	if (!tSock)
	{
		Sock = 0;
		return 0;
	}

	Sock = tSock;
	if (WSAAsyncSelect(
			static_cast<SOCKET>(tSock),
			hWndMain,
			static_cast<unsigned int>(WSA),
			FD_READ | FD_CLOSE) == SOCKET_ERROR)
	{
		CloseSocket();
		return 0;
	}

	unsigned int InitCode = INIT_CODE;
	if (WydSocketSendBytes(tSock, (const char*)&InitCode, 4) < 0)
	{
		CloseSocket();
		return 0;
	}
	Init = 1;
	return tSock;
#else
	sockaddr_in InAddr;
	memset((char*)& InAddr, 0, sizeof(InAddr));
	sockaddr_in local_sin;
	memset((char*)& local_sin, 0, sizeof(local_sin));

	nSendPosition = 0;
	nSentPosition = 0;
	nRecvPosition = 0;
	nProcPosition = 0;

	if (Sock)
		CloseSocket();

	InAddr.sin_addr.S_un.S_addr = inet_addr(HostAddr);
	InAddr.sin_family = AF_INET;
	InAddr.sin_port = htons(Port);
	SOCKET tSock = socket(2, 1, 0);

	if (tSock == -1)
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		MessageBoxA(0, "Initialize socket fai", "ERROR", 0);
		return 0;
	}

	local_sin.sin_family = AF_INET;
	local_sin.sin_addr.S_un.S_addr = ip;
	local_sin.sin_port = 0;

	if (bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1
		|| (ConnectPort += 10,
			local_sin.sin_port = htons(ConnectPort + 5000),
			bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1)
		|| (ConnectPort += 10,
			local_sin.sin_port = htons(ConnectPort + 5000),
			bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1))
	{
		if (tSock == -1)
		{
			return 0;
		}
		else if (connect(tSock, (const struct sockaddr*)&InAddr, 16) >= 0)
		{
			if (WSAAsyncSelect(tSock, hWndMain, WSA, 33) <= 0)
			{
				Sock = tSock;
				unsigned int InitCode = INIT_CODE;
				const int initSent =
					send(tSock, (const char*)&InitCode, 4, 0);
				if (initSent > 0)
					g_wyd_socket_debug.bytes_sent += initSent;
				else if (initSent == SOCKET_ERROR)
					g_wyd_socket_debug.last_error = WSAGetLastError();
				g_wyd_socket_debug.last_connect_result = 1;
				Init = 1;
				return tSock;
			}
			else
			{
				g_wyd_socket_debug.last_error = WSAGetLastError();
				closesocket(tSock);
				Sock = 0;
				return 0;
			}
		}
		else
		{
			g_wyd_socket_debug.last_error = WSAGetLastError();
			closesocket(tSock);
			Sock = 0;
			return 0;
		}
	}
	else
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		MessageBoxA(0, "Binding fail", "ERROR", 0);
		closesocket(tSock);
		return 0;
	}

	return 1;
#endif
}

unsigned int CPSock::SingleConnect(char* HostAddr, int Port, int ip, int WSA)
{
#if defined(OPENWYD_COMPARE) && defined(_DEBUG) && !defined(__EMSCRIPTEN__)
	char compareHost[256]{};
	OpenWydCompareResolveServerEndpoint(
		HostAddr,
		Port,
		compareHost,
		static_cast<unsigned int>(sizeof(compareHost)),
		&Port);
	HostAddr = compareHost;
#endif

	WydSocketRecordConnectAttempt(HostAddr, Port);

#if defined(__EMSCRIPTEN__)
	return ConnectServer(HostAddr, Port, ip, WSA);
#else
	sockaddr_in InAddr;
	memset((char*)&InAddr, 0, sizeof(InAddr));
	sockaddr_in local_sin;
	memset((char*)&local_sin, 0, sizeof(local_sin));

	if (Sock)
	{
		closesocket(Sock);
		Sock = NULL;
	}

	InAddr.sin_addr.S_un.S_addr = inet_addr(HostAddr);
	InAddr.sin_family = AF_INET;
	InAddr.sin_port = htons(Port);
	SOCKET tSock = socket(2, 1, 0);

	if (tSock == -1)
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		MessageBoxA(0, "Initialize single socket fai", "ERROR", 0);
		return 0;
	}

	local_sin.sin_family = AF_INET;
	local_sin.sin_addr.S_un.S_addr = ip;
	local_sin.sin_port = 0;

	if (bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1
		|| (ConnectPort += 10,
			local_sin.sin_port = htons(ConnectPort + 5000),
			bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1)
		|| (ConnectPort += 10,
			local_sin.sin_port = htons(ConnectPort + 5000),
			bind(tSock, (const struct sockaddr*)&local_sin, 16) != -1))
	{
		if (tSock == -1)
		{
			return 0;
		}
		else if (connect(tSock, (const struct sockaddr*)&InAddr, 16) >= 0)
		{
			if (WSAAsyncSelect(tSock, hWndMain, WSA, 33) <= 0)
			{
				Sock = tSock;
				unsigned int InitCode = INIT_CODE;
				const int initSent =
					send(tSock, (const char*)&InitCode, 4, 0);
				if (initSent > 0)
					g_wyd_socket_debug.bytes_sent += initSent;
				else if (initSent == SOCKET_ERROR)
					g_wyd_socket_debug.last_error = WSAGetLastError();
				g_wyd_socket_debug.last_connect_result = 1;
				Init = 1;
				return tSock;
			}
			else
			{
				g_wyd_socket_debug.last_error = WSAGetLastError();
				closesocket(tSock);
				Sock = 0;
				return 0;
			}
		}
		else
		{
			g_wyd_socket_debug.last_error = WSAGetLastError();
			closesocket(tSock);
			Sock = 0;
			return 0;
		}
	}
	else
	{
		g_wyd_socket_debug.last_error = WSAGetLastError();
		MessageBoxA(0, "single Binding fail", "ERROR", 0);
		closesocket(tSock);
		return 0;
	}

	return 1;
#endif
}

int CPSock::Receive()
{
	int Rest = RECV_BUFFER_SIZE - nRecvPosition;
	int tReceiveSize = WydSocketRecvBytes(Sock, &pRecvBuffer[nRecvPosition], Rest);
	if (tReceiveSize == -1)
		return 0;
	if (tReceiveSize == Rest)
		return -1;

	nRecvPosition += tReceiveSize;
	return 1;
}

char* CPSock::ReadMessage(int* ErrorCode, int* ErrorType)
{
	*ErrorCode = 0;
	if (nProcPosition >= nRecvPosition)
	{
		nRecvPosition = 0;
		nProcPosition = 0;
		return 0;
	}

	if (!Init)
	{
		if (nRecvPosition - nProcPosition < 4)
			return 0;

		unsigned int InitCode = *(unsigned int*)&pRecvBuffer[nProcPosition];
		if (InitCode != INIT_CODE)
		{
			*ErrorCode = 2;
			*ErrorType = InitCode;
			return 0;
		}

		Init = 1;
		nProcPosition += 4;
	}

	if ((unsigned int)(nRecvPosition - nProcPosition) < sizeof(MSG_STANDARD))
		return 0;

	unsigned short Size = *(unsigned short*)&pRecvBuffer[nProcPosition];
	unsigned char iKeyWord = pRecvBuffer[nProcPosition + 2];
	unsigned char KeyWord = pKeyWord[iKeyWord * 2];
	unsigned char CheckSum = pRecvBuffer[nProcPosition + 3];
	unsigned int SockType = *(unsigned short*)&pRecvBuffer[nProcPosition + 4];
	unsigned int SockID = *(unsigned short*)&pRecvBuffer[nProcPosition + 6];

	if (RecvQueue[0] != 0)
	{
		char qKeyword;
		if (RecvCount <= 15)
		{
			qKeyword = RecvQueue[RecvCount++];
		}
		else if (EncodeByte != 0)
		{
			char tb = EncodeByte[0];
			if (!tb)
				tb = EncodeByte[3];
			if (!tb)
				tb = 13;
			char Keyword = EncodeByte[2] + EncodeByte[3] - (EncodeByte[1] * tb);
			if (EncodeByte[2] + EncodeByte[3] == tb * EncodeByte[1])
				Keyword = EncodeByte[0];
			qKeyword = Keyword;
		}
		else
		{
			qKeyword = RecvQueue[15] % 2 ? RecvQueue[11] + RecvQueue[13] - this->RecvQueue[9] + 4 
				: RecvQueue[3] + RecvQueue[1] + RecvQueue[5] - 87;
		}

		if (~qKeyword != iKeyWord)
		{
			*ErrorCode = 3;
			*ErrorType = Size;
			return 0;
		}
	}

	if (Size >= RECV_BUFFER_SIZE || Size < sizeof(MSG_STANDARD))
	{
		nRecvPosition = 0;
		nProcPosition = 0;
		*ErrorCode = 2;
		*ErrorType = Size;
		return 0;
	}

	if (Size > nRecvPosition - nProcPosition)
	{
		return 0;
	}

	char* pMsg = &pRecvBuffer[nProcPosition];
	nProcPosition += Size;
	if (nRecvPosition <= nProcPosition)
	{
		nRecvPosition = 0;
		nProcPosition = 0;
	}

	unsigned char Sum1 = 0;
	unsigned char Sum2 = 0;
	int pos = KeyWord;
	for (int i = sizeof(int); i < Size; i++, pos++)
	{
		Sum2 += pMsg[i];

		int rst = pos % 256;
		unsigned char Trans = pKeyWord[rst * 2 + 1];

		int mod = i & 0x3;

		if (mod == 0) 
			pMsg[i] = pMsg[i] - (Trans << 1);
		if (mod == 1) 
			pMsg[i] = pMsg[i] + (Trans >> 3);
		if (mod == 2) 
			pMsg[i] = pMsg[i] - (Trans << 2);
		if (mod == 3) 
			pMsg[i] = pMsg[i] + (Trans >> 5);

		Sum1 += pMsg[i];
	}

	if ((unsigned char)(Sum2 - Sum1) != CheckSum)
	{
		*ErrorCode = 1;
		*ErrorType = Size;
	}

	if (Size >= sizeof(MSG_STANDARD))
		g_wyd_socket_debug.last_recv_opcode = reinterpret_cast<MSG_STANDARD*>(pMsg)->Type;

	return pMsg;
}

int CPSock::CloseSocket()
{
	nSendPosition = 0;
	nSentPosition = 0;
	nRecvPosition = 0;
	nProcPosition = 0;
	Init = 0;
	if (Sock)
		WydSocketCloseHandle(Sock);
	Sock = 0;

	return 1;
}

int CPSock::AddMessage(char* pMsg, int Size)
{
	int Keyword = 0;
	if (SendQueue[0])
	{
		if (SendCount > 15)
		{
			if (EncodeByte)
			{
				// we don't need this now... maaybe we can decompile later...
			}
			else
			{
				if (SendQueue[15] % 2)
					Keyword = SendQueue[11] + SendQueue[13] - SendQueue[9] + 4;
				else
					Keyword = SendQueue[3] + SendQueue[1] + SendQueue[5] - 87;

				Keyword ^= 0xFF;
			}
		}
		else if(SendQueue[0])
		{
			if (SendCount > 15)
			{
				if (SendQueue[15] % 2)
					Keyword = SendQueue[11] + SendQueue[13] - SendQueue[9] + 4;
				else
					Keyword = SendQueue[3] + SendQueue[1] + SendQueue[5] - 87;

				Keyword ^= 0xFF;
			}
			else
				Keyword = SendQueue[SendCount++] ^ 0xFF;
		}
	}

	return AddMessage(pMsg, Size, Keyword);
}

int CPSock::AddMessage(char* pMsg, int Size, int FixedKeyWord)
{
	FixedKeyWord = 0x3;
	if (!Sock)
	{
		ErrCount = 10;

		return 0;
	}

	if (Size + nSendPosition < SEND_BUFFER_SIZE)
	{
		unsigned char iKeyWord = FixedKeyWord;
		if (!FixedKeyWord)
			iKeyWord = rand() % 256;

		unsigned char KeyWord = pKeyWord[iKeyWord * 2];
		
		auto packet = reinterpret_cast<MSG_STANDARD*>(pMsg);
		packet->Size = Size;
		packet->KeyWord = iKeyWord;
		packet->CheckSum = 0;

		packet->Tick = CurrentTime;
		LastSendTime = CurrentTime;

		unsigned char Sum1 = 0;
		unsigned char Sum2 = 0;

		int pos = KeyWord;
		int i = 4;

		while (i < Size)
		{
			Sum1 += pMsg[i];

			int rst = pos % 256;
			unsigned char Trans = pKeyWord[rst * 2 + 1];
			int mod = i & 3;

			if (!mod)
				pSendBuffer[i + nSendPosition] = pMsg[i] + 2 * Trans;
			else if (mod == 1)
				pSendBuffer[i + nSendPosition] = pMsg[i] - ((int)Trans >> 3);
			else if (mod == 2)
				pSendBuffer[i + nSendPosition] = pMsg[i] + 4 * Trans;
			else if (mod == 3)
				pSendBuffer[i + nSendPosition] = pMsg[i] - ((int)Trans >> 5);

			Sum2 += pSendBuffer[i++ + nSendPosition];
			++pos;
		}

		unsigned char checkSum = Sum2 - Sum1;
		packet->CheckSum = checkSum;
		memcpy(&pSendBuffer[nSendPosition], pMsg, 4u);

		nSendPosition += Size;

		SendMessageA();
		return 1;
	}

	ErrCount = 1;
	return 0;
}

bool CPSock::SendMessageA()
{
	if (!Sock)
	{
		nSendPosition = 0;
		nSentPosition = 0;

		return false;
	}

	if (nSentPosition > 0)
		RefreshSendBuffer();

	char temp[256] = { 0 };
	if (nSendPosition <= SEND_BUFFER_SIZE && nSendPosition >= 0)
	{
		if (nSentPosition > nSendPosition || nSentPosition >= SEND_BUFFER_SIZE || nSentPosition < 0)
		{
			sprintf_s(temp, "err, send2 %d %d %d", nSendPosition, nSentPosition, Sock);

			//Log(temp, "-system", 0);
			nSendPosition = 0;
			nSentPosition = 0;
		}

		for (int i = 0; i < 1; ++i)
		{
			int tSend = WydSocketSendBytes(Sock, &pSendBuffer[nSentPosition], nSendPosition - nSentPosition);
			if (tSend == -1)
				WSAGetLastError();
			else
				nSentPosition += tSend;

			if (nSentPosition >= nSendPosition && tSend != -1)
			{
				nSendPosition = 0;
				nSentPosition = 0;

				return true;
			}
		}

		return nSendPosition < SEND_BUFFER_SIZE;
	}
	
	sprintf_s(temp, "err,send1 %d %d %d", nSendPosition, nSentPosition, Sock);
	//Log(temp, "-system", 0);
	nSendPosition = 0;
	nSentPosition = 0;
	return false;
}

int CPSock::SendOneMessage(char* Msg, int Size)
{
	WydSocketRecordSentOpcode(Msg, Size);
#if defined(__EMSCRIPTEN__)
    if (this == g_pSocketManager && !Sock && Msg && Size >= 12 && Size <= 8192) {
        const int sent = EM_ASM_INT({
            if (!Module['soloSend']) return -1;
            return Module['soloSend'](HEAPU8.slice($0, $0 + $1));
        }, Msg, Size);
        if (sent >= 0) return sent;
    }
#endif
	AddMessage(Msg, Size);

	return SendMessageA();
}

int CPSock::SendOneMessageKeyword(char* Msg, int Size, int Keyword)
{
	WydSocketRecordSentOpcode(Msg, Size);
	AddMessage(Msg, Size, Keyword);

	return SendMessageA();
}

int CPSock::AddMessage2(char* pMsg, int Size)
{
	if (!Sock)
		return 0;

	if (Size + nSendPosition > SEND_BUFFER_SIZE)
		return 0;

	memcpy(&pSendBuffer[nSendPosition], pMsg, Size);
	nSendPosition += Size;

	return 1;
}

char* CPSock::ReadMessage2(int* ErrorCode, int* ErrorType)
{
	*ErrorCode = 0;

	if (nProcPosition >= nRecvPosition)
	{
		nRecvPosition = 0;
		nProcPosition = 0;
	}
	else if ((unsigned int)(nRecvPosition - nProcPosition) >= 12)
	{
		auto pMsg = &pRecvBuffer[nProcPosition];

		nProcPosition += *(WORD*)pMsg;

		if (nRecvPosition <= nProcPosition)
		{
			nRecvPosition = 0;
			nProcPosition = 0;
		}

		return pMsg;
	}

	return nullptr;
}

void CPSock::RefreshRecvBuffer()
{
	int left = nRecvPosition - nProcPosition;

	if (left > 0 && left <= RECV_BUFFER_SIZE)
	{
		// Source and destination are ranges of the same allocation. memcpy has
		// undefined behavior for overlap and corrupts packets on implementations
		// that copy forward in larger chunks.
		memmove(pRecvBuffer, &pRecvBuffer[nProcPosition], left);

		nProcPosition = 0;
		nRecvPosition -= left;
	}
}

void CPSock::RefreshSendBuffer()
{
	int left = nSendPosition - nSentPosition;

	if (left > 0 && left <= SEND_BUFFER_SIZE)
	{
		// Keep the unsent tail of the send buffer. The original transcription
		// accidentally copied from pRecvBuffer, which replaces outgoing bytes
		// with unrelated incoming traffic after any partial socket write.
		memmove(pSendBuffer, &pSendBuffer[nSentPosition], left);

		nSentPosition = 0;
		nSendPosition -= left;
	}
}

extern "C" const char* wyd_socket_last_host()
{
	return g_wyd_socket_debug.last_host;
}

extern "C" const char* wyd_socket_last_proxy_url()
{
	return g_wyd_socket_debug.last_proxy_url;
}

extern "C" int wyd_socket_last_port()
{
	return g_wyd_socket_debug.last_port;
}

extern "C" int wyd_socket_last_connect_result()
{
	return g_wyd_socket_debug.last_connect_result;
}

extern "C" int wyd_socket_last_error()
{
	return g_wyd_socket_debug.last_error;
}

extern "C" unsigned int wyd_socket_bytes_sent()
{
	return static_cast<unsigned int>(g_wyd_socket_debug.bytes_sent & 0xFFFFFFFFu);
}

extern "C" unsigned int wyd_socket_bytes_received()
{
	return static_cast<unsigned int>(g_wyd_socket_debug.bytes_received & 0xFFFFFFFFu);
}

extern "C" unsigned int wyd_socket_last_sent_opcode()
{
	return g_wyd_socket_debug.last_sent_opcode;
}

extern "C" unsigned int wyd_socket_last_recv_opcode()
{
	return g_wyd_socket_debug.last_recv_opcode;
}

#if defined(__EMSCRIPTEN__)
extern "C" unsigned int wyd_socket_wasm_message_callbacks()
{
	return static_cast<unsigned int>(
		g_wyd_socket_debug.wasm_message_callbacks & 0xFFFFFFFFu);
}

extern "C" unsigned int wyd_socket_wasm_select_post_attempts()
{
	return static_cast<unsigned int>(
		g_wyd_socket_debug.wasm_select_post_attempts & 0xFFFFFFFFu);
}

extern "C" unsigned int wyd_socket_wasm_select_post_success()
{
	return static_cast<unsigned int>(
		g_wyd_socket_debug.wasm_select_post_success & 0xFFFFFFFFu);
}

extern "C" unsigned int wyd_socket_wasm_last_select_event()
{
	return g_wyd_socket_debug.wasm_last_select_event;
}

extern "C" unsigned int wyd_socket_wasm_async_message()
{
	return g_wyd_socket_debug.wasm_async_message;
}

extern "C" unsigned int wyd_socket_wasm_async_events()
{
	return g_wyd_socket_debug.wasm_async_events;
}

extern "C" unsigned int wyd_socket_wasm_recv_buffered()
{
	return g_wyd_socket_debug.wasm_recv_buffered;
}

extern "C" unsigned int wyd_socket_wasm_read_notification_pending()
{
	return g_wyd_socket_debug.wasm_read_notification_pending;
}
#endif
