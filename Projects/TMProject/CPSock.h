#pragma once

#define RECV_BUFFER_SIZE 131072
#define SEND_BUFFER_SIZE 131072

#define MAX_KEYWORD_QUEUE 16

#define INIT_CODE 521270033

#if defined(__EMSCRIPTEN__) || \
	(defined(OPENWYD_COMPARE) && defined(_DEBUG))
struct WydCompareNetworkIngressStatus
{
	unsigned int protocolVersion;
	unsigned int generation;
	unsigned long long frameId;
	unsigned int armGeneration;
	unsigned int availableBytes;
	unsigned int capacityBytes;
	unsigned int availableAtArm;
	unsigned int capacityAtArm;
	unsigned int quotaBytes;
	unsigned int consumedBytes;
	unsigned int remainingBytes;
	bool armed;
	bool active;
};

enum WydCompareNetworkIngressArmResult
{
	WYD_COMPARE_INGRESS_ARM_INVALID = 0,
	WYD_COMPARE_INGRESS_ARMED = 1,
	WYD_COMPARE_INGRESS_ARM_STALE = 2,
	WYD_COMPARE_INGRESS_ARM_BUSY = 3,
	WYD_COMPARE_INGRESS_ARM_QUOTA_EXCEEDED = 4,
};

void WydCompareNetworkIngressEnable();
bool WydCompareNetworkIngressQuery(
	unsigned long long requestedFrameId,
	WydCompareNetworkIngressStatus* status);
int WydCompareNetworkIngressArm(
	unsigned long long frameId,
	unsigned int expectedGeneration,
	unsigned int quotaBytes);
bool WydCompareNetworkIngressHasPendingFrame(
	unsigned long long frameId);
bool WydCompareNetworkIngressBeginFrame(
	unsigned long long frameId);
bool WydCompareNetworkIngressEndFrame(
	unsigned long long frameId);
void WydCompareNetworkIngressCancel();
#endif

class CPSock
{
public:
	CPSock();
	~CPSock();

	bool WSAInitialize();
	unsigned int StartListen(HWND hWnd, int ip, int port, int WSA);
	unsigned int ConnectServer(char* HostAddr, int Port, int ip, int WSA);
	unsigned int SingleConnect(char* HostAddr, int Port, int ip, int WSA);
	int Receive();
	char* ReadMessage(int* ErrorCode, int* ErrorType);
	int CloseSocket();
	int AddMessage(char* pMsg, int Size);
	int AddMessage(char* pMsg, int Size, int FixedKeyWord);
	bool SendMessageA();
	int SendOneMessage(char* Msg, int Size);
	int SendOneMessageKeyword(char* Msg, int Size, int Keyword);
	int AddMessage2(char* pMsg, int Size);
	char* ReadMessage2(int* ErrorCode, int* ErrorType);
	void RefreshRecvBuffer();
	void RefreshSendBuffer();

	unsigned int Sock;
	char* pSendBuffer;
	char* pRecvBuffer;
	int nSendPosition;
	int nRecvPosition;
	int nProcPosition;
	int nSentPosition;
	int Init;

	char SendQueue[MAX_KEYWORD_QUEUE];
	char RecvQueue[MAX_KEYWORD_QUEUE];

	int SendCount;
	int RecvCount;
	int ErrCount;
};
