/*
 *  Copyright (C) 2021  The DOSBox Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include "config.h"

#if defined(C_SDL_NET) || defined(C_SDL2_NET)
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include "ethernet_ethnet.h"
#include "dosbox.h"
#include "logging.h"
#include "callback.h"
#include "timer.h"
#include "pic.h"
#include "support.h" /* strcasecmp */
#if defined(C_SDL2_NET) && C_SDL2_NET
#include <SDL2/SDL_net.h>
#else
#include "SDL_net.h"
#endif

#include <assert.h>
#include <algorithm>
#include <chrono>
#include <deque>

#define ETHNETBUFFERSIZE 4096

struct packetBuffer {
	uint8_t buffer[1024];
	int16_t packetSize;  // Packet size remaining in read
	int16_t packetRead;  // Bytes read of total packet
	bool inPacket;      // In packet reception flag
	bool connected;		// Connected flag
	bool waitsize;
};

struct PackedIP {
	Uint32 host;
	Uint16 port;
} GCC_ATTRIBUTE(packed);

#define CONVIP(hostvar) hostvar & 0xff, (hostvar >> 8) & 0xff, (hostvar >> 16) & 0xff, (hostvar >> 24) & 0xff
#define CONVIPX(hostvar) hostvar[0], hostvar[1], hostvar[2], hostvar[3], hostvar[4], hostvar[5]

struct ethnetnetaddr {
	Uint8 netnum[4];   // Both are big endian
	Uint8 netnode[6];
} localEthnetAddr;

static uint32_t udpPort = 0;
static int UDPChannel = 0;						// Channel used by UDP connection
static bool isEthnetServer = false;
//static bool isEthnetConnected = false;
static IPaddress ethnetServerIp;  // IPAddress for server's listening port
static IPaddress ethnetServConnIp;			// IPAddress for client connection to server
static UDPsocket ethnetServerSocket;  // Listening server socket
static UDPsocket ethnetClientSocket = NULL;
static uint32_t ethnetServerTimeoutCheck = 0;
//static uint8_t recvBuffer[ETHNETBUFFERSIZE];	// Incoming packet buffer

static packetBuffer incomingPacket;

struct l2tp_ethernet_mac_addr_t {
	unsigned char		a[6]={0};
};

struct l2tp_client_t {
	struct l2tp_ethernet_mac_addr_t their_mac_address;
	struct l2tp_ethernet_mac_addr_t my_mac_address;
	uint32_t		their_control_connection_id = 0;
	uint32_t		my_control_connection_id = 0;
	uint32_t		router_id = 0;
	uint16_t		Ns = 0,Nr = 0;
	uint32_t		timeout = 0;
	uint32_t		hello = 0;
	uint32_t		hello_accept = 0;
	uint32_t		their_session_id = 0;
	uint32_t		my_session_id = 0;
	IPaddress		clientIP;
	bool			active = false;
	bool			call_active = false;
	bool			ethpkt_ok = false;
	bool			link_up = true;		/* what the client says, older versions say nothing */
	bool			link_sent = false;	/* what the client was told about the others */
	uint32_t		link_next = 0;		/* when to tell it again */
	uint32_t		speed = 0;		/* link speed setting of the client, 0 = no limit */
	uint32_t		speed_sent = 0;		/* negotiated link speed that the client was told */
};

#define MAX_CLIENTS		(64)
#define SOCKETTABLESIZE		MAX_CLIENTS

static l2tp_client_t l2tp_client[MAX_CLIENTS];

EthnetEthernetConnection::EthnetEthernetConnection()
      : EthernetConnection()
{
}

static bool ethnetLocalLink = false; /* the guest uses the network card, see SetLinkUp() */

EthnetEthernetConnection::~EthnetEthernetConnection()
{
	ethnetLocalLink = false;
}

bool EthnetEthernetConnection::Initialize(Section* config)
{
	(void)config;
    if(SDLNet_Init() == -1) {
        LOG_MSG("SDLNet_Init failed: %s\n", SDLNet_GetError());
        return false;
    }
    SDLNetInited = true;
    return true;
}

bool ETHNET_isConnectedToServer(Bits tableNum, IPaddress ** ptrAddr) {
	if(tableNum >= SOCKETTABLESIZE) return false;
	*ptrAddr = &l2tp_client[tableNum].clientIP;
	return l2tp_client[tableNum].active;
}

// WARNING: This is a non-standard protocol loosely based on L2TP (Layer 2 Tunneling Protocol).
//          If there is any interest in making this work with other standard L2TP ethernet tunneling implementations,
//          patches are welcome.

static uint16_t l2tp_ns = 0;
static uint16_t l2tp_nr = 0;
static struct l2tp_ethernet_mac_addr_t l2tp_cli_mac_addr;
static struct l2tp_ethernet_mac_addr_t l2tp_svr_mac_addr;
static uint32_t l2tp_cli_control_connection_id = 0;/*NTS: L2TPv2 defines this as 16:16 tunnel_id:session_id*/
static uint32_t l2tp_svr_control_connection_id = 0;
static uint32_t l2tp_cli_session_id = 0;/*NTS: L2TPv2 defines this as 16:16 tunnel_id:session_id*/
static uint32_t l2tp_svr_session_id = 0;
static uint32_t l2tp_cli_router_id = 0;/*NTS: L2TPv2 defines this as 16:16 tunnel_id:session_id*/
static uint32_t l2tp_svr_router_id = 0;
static uint32_t l2tp_cli_hello = 0;
static uint32_t l2tp_cli_timeout = 0;
static uint32_t l2tp_cli_hello_accept = 0;
static bool l2tp_ethpkt_ok = false;

enum ethnet_client_state_t {
	ETHNET_CLIENT_IDLE=0,		/* not connected */
	ETHNET_CLIENT_WAIT_SCCRP,	/* connecting, first answer of the server not received yet */
	ETHNET_CLIENT_WAIT_ICRP,	/* connecting, second answer of the server not received yet */
	ETHNET_CLIENT_CONNECTED,
	ETHNET_CLIENT_RECONNECT_WAIT	/* connection lost, next attempt at ethnetClientStart */
};

static ethnet_client_state_t ethnetClientState = ETHNET_CLIENT_IDLE;
static bool ethnetRemoteLink = false; /* what the server says about the other machines */
static bool ethnetLinkSent = false; /* what the server was told about this one */
static uint32_t ethnetLinkNext = 0; /* when to tell it again */
static uint32_t ethnetClientStart = 0; /* start of the attempt to connect, or when the next one is due */

/* connection lost, ETHNET_ClientLoop() tries to connect again */
static bool ClientIsReconnecting(void) {
	return ethnetClientState != ETHNET_CLIENT_IDLE && ethnetClientState != ETHNET_CLIENT_CONNECTED;
}

static void l2tp_datamsg_hdr(unsigned char* &w,unsigned char *wf,uint32_t session_id) {
	if ((w+12) > wf) return;

	*w++ = 0x00;/* Txxxxxxx T=0 */
	*w++ = 3;
	*((uint16_t*)w) = 0; w+=2; /* reserved */
	*((uint32_t*)w) = htobe32(session_id); w+=4; /* Control Connection ID */
}

static void l2tp_ctrlmsg_hdr(unsigned char* &w,unsigned char *wf,uint32_t ctrl_conn_id,uint16_t ns,uint16_t nr) {
	if ((w+12) > wf) return;

	/* [https://www.rfc-editor.org/info/rfc3931/#section-3.2.1] */
	*w++ = 0xC8;/* TLxxSxxx T=1 L=1 S=1 */
	*w++ = 3;
	*((uint16_t*)w) = 0; w+=2; /* length (set to 0 for now) */
	*((uint32_t*)w) = htobe32(ctrl_conn_id); w+=4; /* Control Connection ID */
	*((uint16_t*)w) = htobe16(ns); w+=2;
	*((uint16_t*)w) = htobe16(nr); w+=2;
}

static void l2tp_ctrlmsg_hdr_update(unsigned char *base,unsigned char* &w,unsigned char *wf) {
	(void)wf;

	size_t sz = (w-base);
	*((uint16_t*)(base+2)) = htobe16((uint16_t)sz);
}

static void l2tp_avp_begin(unsigned char* &w,unsigned char *wf,bool mandatory,uint16_t vendor_id,uint16_t attribute_type) {
	if ((w+6) > wf) return;

	/* [https://www.rfc-editor.org/info/rfc3931/#section-5.1] */
	*((uint16_t*)w) = htobe16((mandatory?0x8000u:0u)); w+=2; /* MHrrrrLLLLLLLLLL M=mandatory H=0 */
	*((uint16_t*)w) = htobe16(vendor_id); w+=2;
	*((uint16_t*)w) = htobe16(attribute_type); w+=2;
	/* attribute value follows, so start writing! */
}

static void l2tp_avp_end(unsigned char *base,unsigned char* &w,unsigned char *wf) {
	(void)wf;

	size_t sz = (w-base);
	uint16_t t = be16toh(*((uint16_t*)base));
	*((uint16_t*)base) = htobe16((t & ~0x3FFu) | (sz & 0x3FFu)); /* length is low 10 bits */
}

#define AVP_CTRL_MSG_TYPE                           0
# define AVP_CTRL_MSG_TYPE_SCCRQ                    1
# define AVP_CTRL_MSG_TYPE_SCCRP                    2
# define AVP_CTRL_MSG_TYPE_SCCCN                    3
# define AVP_CTRL_MSG_TYPE_StopCCN                  4
# define AVP_CTRL_MSG_TYPE_HELLO                    6
# define AVP_CTRL_MSG_TYPE_ICRQ                     10
# define AVP_CTRL_MSG_TYPE_ICRP                     11
# define AVP_CTRL_MSG_TYPE_ICCN                     12
# define AVP_CTRL_MSG_TYPE_SLI                      16
# define AVP_CTRL_MSG_TYPE_ACK                      20
#define AVP_CTRL_FRAMING_CAPS                       3
#define AVP_CTRL_HOST_NAME                          7
#define AVP_CTRL_VENDOR_NAME                        8
#define AVP_CTRL_FRAMING_TYPE                       19
#define AVP_CTRL_ROUTER_ID                          60
#define AVP_CTRL_ASSN_CTRL_CONN_ID                  61
#define AVP_CTRL_PSW_CAP_LIST                       62
#define AVP_CTRL_ASSN_LOCAL_SESSION_ID              63
#define AVP_CTRL_ASSN_REMOTE_SESSION_ID             64
#define AVP_CTRL_CIRCUIT_STATUS                     71
#define AVP_CTRL_TX_CONNECT_SPEED                   74

/* L2TP AVPs have a vendor ID field---use it for our extensions */
#define AVP_VENDOR_ID_DOSBOX                        0xD05B
# define AVP_CTRL_MSG_DOSBOX_MAC_ADDRESS            0x4000 /* client/server: provide each other the ethernet MAC address of the network card for routing purposes */

struct L2TPpacket {
	/* NTS: There is nothing in this struct that requires a custom move or copy constructor---yet */
	std::vector<unsigned char>		raw; /* this is a way for the data to persist if desired */
	bool					iscontrol=false; /*T*/
	bool					isdata=false; /*T*/
	bool					didrecv=false;
	size_t					read=0;
	size_t					write=0;
	size_t					length_field=0; /*length field offset or 0 if none */
	size_t					seq_field=0; /* Nr/Ns field offset or 0 if none */
	uint8_t					ver=0;
	uint16_t				Ns=0,Nr=0;
	uint16_t				length=0;
	uint32_t				use_connection_id=0;
	uint32_t				use_session_id=0;

	struct avp_t {
		bool				M=false;
		bool				H=false;
		uint16_t			vendor_id=0;
		uint16_t			attribute_type=0;
		uint16_t			length=0;
		unsigned char*			data=NULL;
	};

	std::vector<struct avp_t>		recv_avp;//WARNING: points at buffer on recv, invalidated on resize
	std::map<uint32_t/*vendor:attr*/,uint16_t> recv_avp_map;//NTS: There is no way any packet would have more than 0xFFFF AVPs!

	L2TPpacket &clear(void) {
		raw.clear();
		recv_avp.clear();
		recv_avp_map.clear();
		iscontrol=false;
		write=read=0;
		length_field=0;
		seq_field=0;
		use_connection_id=0;
		use_session_id=0;
		return *this;
	}
	L2TPpacket &setseq(const uint16_t ns,const uint16_t nr) {
		Ns=ns;
		Nr=nr;
		return *this;
	}
	L2TPpacket &needs(const size_t sz) {//invalidates pointers!
		if (raw.size() < sz) {
			raw.resize(sz);
			recv_avp.clear();//pointers in struct, this invalidates them!
			recv_avp_map.clear();
		}

		return *this;
	}
	L2TPpacket &needsmore(const size_t sz) {//invalidates pointers!
		return needs(sz+write);
	}
	unsigned char *writeptr(void) {
		return raw.data()+write;
	}
	unsigned char *writefence(void) {
		return raw.data()+raw.size();
	}
	void writeptrupdate(unsigned char *w) {
		assert(w <= writefence());
		write = size_t(w - raw.data());
	}
	size_t canwrite(void) const {
		return raw.size()-write;
	}

	unsigned char *readptr(void) {
		return raw.data()+read;
	}
	unsigned char *readfence(void) {
		return raw.data()+raw.size();
	}
	void readptrupdate(unsigned char *w) {
		assert(w <= readfence());
		read = size_t(w - raw.data());
	}
	size_t canread(void) const {
		return raw.size()-read;
	}

	L2TPpacket &session_id(const uint32_t sid) {
		use_session_id = sid;
		return *this;
	}
	uint32_t session_id(void) const {
		return use_session_id;
	}

	L2TPpacket &rewrite_session_id(void) {
		if (isdata && read >= 8 && raw.size() >= 8) {
			unsigned char *p = raw.data()+4;
			*((uint32_t*)p) = htobe32(use_session_id);
		}

		return *this;
	}

	L2TPpacket &connection_id(const uint32_t cid) {
		use_connection_id = cid;
		return *this;
	}
	uint32_t connection_id(void) const {
		return use_connection_id;
	}
	L2TPpacket &begin_control(void) {
		if (write == 0) {
			/* [https://www.rfc-editor.org/info/rfc3931/#section-5.4.1] */
			/* [https://www.rfc-editor.org/info/rfc3931/#section-3.1] */
			iscontrol=true;
			needsmore(12);
			unsigned char *w = writeptr();
			l2tp_ctrlmsg_hdr(w,writefence(),use_connection_id,Ns,Nr);
			writeptrupdate(w);
		}

		return *this;
	}
	L2TPpacket &begin_data(void) {
		if (write == 0) {
			isdata=true;
			needsmore(12);
			unsigned char *w = writeptr();
			l2tp_datamsg_hdr(w,writefence(),use_session_id);
			writeptrupdate(w);
		}

		return *this;
	}
	L2TPpacket &finishwrite(void) {
		if (write) {
			if (iscontrol) {
				unsigned char *w = writeptr();
				l2tp_ctrlmsg_hdr_update(raw.data(),w,writefence());
			}
		}

		return *this;
	}
	L2TPpacket &fillUDPpacket(UDPpacket &udp,int channel) {
		memset(&udp,0,sizeof(udp));
		if (write) udp.len = write;
		else udp.len = raw.size();
		udp.maxlen = raw.size();
		udp.channel = channel;
		udp.data = raw.data();
		return *this;
	}

	L2TPpacket &fillUDPpacketForRecv(UDPpacket &udp,const uint32_t expect) {
		needs(expect);
		memset(&udp,0,sizeof(udp));
		udp.len = 0;
		udp.maxlen = expect;
		udp.channel = -1;
		udp.data = raw.data();
		return *this;
	}

	const struct avp_t *recv_lookup_avp(const uint16_t a,const uint16_t v=0) const {
		const uint32_t key = a | (v << 16u);
		auto i = recv_avp_map.find(key);
		if (i != recv_avp_map.end() && i->second < recv_avp.size()) return &recv_avp[i->second];
		return NULL;
	}

	L2TPpacket &avp_message_type(const uint16_t mt) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/true,/*vendor*/0,/*attribute type*/AVP_CTRL_MSG_TYPE);
		*((uint16_t*)w) = htobe16(mt);w+=2;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint16_t avp_message_type(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_MSG_TYPE);
		if (avp && avp->length >= 2) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint16_t mt = be16toh(*((uint16_t*)r)); r+=2;
			assert(r <= rf);
			return mt;
		}
		return 0;
	}

	L2TPpacket &avp_host_name(const char *n) {
		const size_t len = strlen(n);
		needsmore(8+len);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/true,/*vendor*/0,/*attribute type*/AVP_CTRL_HOST_NAME);
		if (len) { memcpy(w,n,len); w += len; }
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}

	L2TPpacket &avp_vendor_name(const char *n) {
		const size_t len = strlen(n);
		needsmore(8+len);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/true,/*vendor*/0,/*attribute type*/AVP_CTRL_VENDOR_NAME);
		if (len) { memcpy(w,n,len); w += len; }
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}

	L2TPpacket &avp_router_id(const uint32_t rid) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_ROUTER_ID);//FIXME: xl2tpd doesn't like this send as mandatory??
		*((uint32_t*)w) = htobe32(rid);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_router_id(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_ROUTER_ID);
		if (avp && avp->length >= 4) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint32_t rid = be32toh(*((uint16_t*)r)); r+=4;
			assert(r <= rf);
			return rid;
		}
		return 0;
	}

	L2TPpacket &avp_local_session_id(const uint32_t ccid) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_ASSN_LOCAL_SESSION_ID);//FIXME: xl2tpd doesn't like this send as mandatory??
		*((uint32_t*)w) = htobe32(ccid);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_local_session_id(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_ASSN_LOCAL_SESSION_ID);
		if (avp && avp->length >= 4) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint32_t ccid = be32toh(*((uint32_t*)r)); r+=4;
			assert(r <= rf);
			return ccid;
		}
		return 0;
	}

	L2TPpacket &avp_dosbox_mac_address(const struct l2tp_ethernet_mac_addr_t &ema) {
		needsmore(48);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/AVP_VENDOR_ID_DOSBOX,/*attribute type*/AVP_CTRL_MSG_DOSBOX_MAC_ADDRESS);//FIXME: xl2tpd doesn't like this send as mandatory??
		memcpy(w,ema.a,6);w+=6;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	bool avp_get_dosbox_mac_address(struct l2tp_ethernet_mac_addr_t &ema) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_MSG_DOSBOX_MAC_ADDRESS,AVP_VENDOR_ID_DOSBOX);
		if (avp && avp->length >= 6) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			memcpy(ema.a,r,6);r+=6;
			assert(r <= rf);
			return true;
		}
		return false;
	}

	L2TPpacket &avp_remote_session_id(const uint32_t ccid) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_ASSN_REMOTE_SESSION_ID);//FIXME: xl2tpd doesn't like this send as mandatory??
		*((uint32_t*)w) = htobe32(ccid);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_remote_session_id(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_ASSN_REMOTE_SESSION_ID);
		if (avp && avp->length >= 4) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint32_t ccid = be32toh(*((uint32_t*)r)); r+=4;
			assert(r <= rf);
			return ccid;
		}
		return 0;
	}

	/* [https://www.rfc-editor.org/info/rfc3931/#section-5.4.5] bit 0: active, bit 1: new */
	L2TPpacket &avp_circuit_status(const bool active,const bool isnew=false) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_CIRCUIT_STATUS);
		*((uint16_t*)w) = htobe16((active?1u:0u) | (isnew?2u:0u));w+=2;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	bool avp_circuit_status_active(const bool if_missing) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_CIRCUIT_STATUS);
		if (avp && avp->length >= 2) return (be16toh(*((uint16_t*)avp->data)) & 1u) != 0;
		return if_missing;
	}

	/* [https://www.rfc-editor.org/info/rfc3931/#section-5.4.4] 64 bits, bits per second, for both directions */
	L2TPpacket &avp_connect_speed(const uint32_t bps) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_TX_CONNECT_SPEED);
		*((uint32_t*)w) = 0;w+=4;
		*((uint32_t*)w) = htobe32(bps);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_connect_speed(void) const { /* 0 = not known */
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_TX_CONNECT_SPEED);
		if (avp && avp->length >= 8) {
			if (be32toh(*((uint32_t*)avp->data)) != 0) return 0xFFFFFFFFu;
			return be32toh(*((uint32_t*)(avp->data+4)));
		}
		return 0;
	}

	L2TPpacket &avp_assigned_control_connection_id(const uint32_t ccid) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_ASSN_CTRL_CONN_ID);//FIXME: xl2tpd doesn't like this send as mandatory??
		*((uint32_t*)w) = htobe32(ccid);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_assigned_control_connection_id(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_ASSN_CTRL_CONN_ID);
		if (avp && avp->length >= 4) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint32_t ccid = be32toh(*((uint32_t*)r)); r+=4;
			assert(r <= rf);
			return ccid;
		}
		return 0;
	}

	L2TPpacket &avp_framing_caps(const uint32_t fc) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_FRAMING_CAPS);
		*((uint32_t*)w) = htobe32(fc);w+=4;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint32_t avp_framing_caps(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_FRAMING_CAPS);
		if (avp && avp->length >= 4) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint32_t fc = be32toh(*((uint32_t*)r)); r+=4;
			assert(r <= rf);
			return fc;
		}
		return 0;
	}

	L2TPpacket &avp_framing_type(const uint16_t ft) {
		needsmore(32);
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_FRAMING_TYPE);//FIXME: xl2tpd doesn't like this send as mandatory??
		*((uint16_t*)w) = htobe16(ft);w+=2;
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}
	uint16_t avp_framing_type(void) const {
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_FRAMING_CAPS);
		if (avp && avp->length >= 2) {
			unsigned char *r = avp->data,*rf = avp->data+avp->length;
			uint16_t ft = be16toh(*((uint16_t*)r)); r+=2;
			assert(r <= rf);
			return ft;
		}
		return 0;
	}

	bool get_avp_pseudowire_capabilities_list(std::vector<uint16_t> &v) const {
		v.clear();
		const struct avp_t *avp = recv_lookup_avp(AVP_CTRL_PSW_CAP_LIST);
		if (avp) {
			const size_t sz = size_t(avp->length / 2u);
			unsigned char *r = avp->data,*rf = avp->data+avp->length;

			v.resize(sz);
			uint16_t *d = v.data();
			for (size_t i=0;i < sz;i++) { *d++ = be16toh(*((uint16_t*)r)); r+=2; }

			assert(r <= rf);
			return true;
		}
		return false;
	}

	L2TPpacket &avp_pseudowire_capabilities_list(const std::vector<uint16_t> &v) {
		needsmore(8+(v.size()*2u));
		unsigned char *w = writeptr(),*ab = w,*wf = writefence();
		l2tp_avp_begin(w,wf,/*mandatory*/false,/*vendor*/0,/*attribute type*/AVP_CTRL_PSW_CAP_LIST);//FIXME: xl2tpd doesn't like this send as mandatory??
		for (auto i=v.begin();i!=v.end();i++) { *((uint16_t*)w) = htobe16(*i);w+=2; }
		l2tp_avp_end(ab,w,wf);
		writeptrupdate(w);
		return *this;
	}

	L2TPpacket &didRecv(UDPpacket &udp) {
		if (udp.len >= 0 && (size_t)udp.len <= raw.size() && udp.data == raw.data()) {
			raw.resize((size_t)udp.len);
			didrecv = true;
			read = 0;

			if (udp.len >= 2) {
				unsigned char *r = readptr(),*rf = readfence();
				uint16_t h = be16toh(*((uint16_t*)r)); r+=2;
				ver = (h & 0xFu);
				if ((h&0xC800u) == 0xC800u && udp.len >= 12) { /*If T=1, L=1, S=1*/
					iscontrol = true; 
					length_field = size_t(r-raw.data());
					length = be16toh(*((uint16_t*)r)); r+=2;
					use_connection_id = be32toh(*((uint32_t*)r)); r+=4;
					seq_field = size_t(r-raw.data());
					Ns = be16toh(*((uint16_t*)r)); r+=2;
					Nr = be16toh(*((uint16_t*)r)); r+=2;

					/* followed by AVPs */
					while ((r+6) <= rf) {
						/* [https://www.rfc-editor.org/info/rfc3931/#section-5.1] */
						struct avp_t a;

						unsigned char *ab = r;

						uint16_t hml = be16toh(*((uint16_t*)r)); r+=2;
						a.M = !!(hml & 0x8000u);
						a.H = !!(hml & 0x4000u);
						a.length = hml & 0x3FFu;
						if (a.length < 6) break;

						a.vendor_id = be16toh(*((uint16_t*)r)); r+=2;
						a.attribute_type = be16toh(*((uint16_t*)r)); r+=2;

						LOG_MSG("M=%u H=%u length=%u vendor_id=%u attr=%u",
							a.M,a.H,a.length,a.vendor_id,a.attribute_type);

						if ((ab+a.length) > rf) break;

						a.length -= 6;
						a.data = r;

						{
							const uint32_t key = a.attribute_type | (a.vendor_id << 16u);
							auto i=recv_avp_map.find(key);
							if (i==recv_avp_map.end()) recv_avp_map[key] = recv_avp.size();
						}

						recv_avp.push_back(a);
						r += a.length;
					}

					//if (r < rf) LOG_MSG("%u bytes left to parse",(unsigned int)(rf-r));
				}
				else if ((h&0x8000u) == 0) { /* data packet */
					/* session header over UDP:
					 *
					 * <Txxxxxxxxxx ver> <reserved> T=0
					 * <session ID>
					 *
					 * <optional L2-specific sublayer> (but we don't use this, so it's not there in OUR conversations)
					 *
					 * <payload>
					 */
					isdata = true;
					use_session_id = 0;
					length = udp.len;
					r += 2;

					if ((r+4) <= rf) {
						use_session_id = be32toh(*((uint32_t*)r)); r+=4;
					}
				}

				readptrupdate(r);
			}
		}

		return *this;
	}
};

static void ClientSetSpeed(uint32_t speed);

struct l2tp_client_t *lookup_client(const IPaddress &ip,const L2TPpacket &pkt) {
	size_t i=0;

	while (i < MAX_CLIENTS) {
		l2tp_client_t *c = &l2tp_client[i++];

		if (c->active && c->clientIP.host == ip.host && c->clientIP.port == ip.port) {
			if (pkt.iscontrol) {
				if (c->my_control_connection_id && c->my_control_connection_id == pkt.connection_id())
					return c;
			}
			else if (pkt.isdata) {
				if (c->my_session_id && c->my_session_id == pkt.session_id())
					return c;
			}
		}
	}

	return NULL;
}

struct l2tp_client_t *new_client(const IPaddress &ip,const L2TPpacket &pkt) {
	size_t i=0;

	(void)pkt;

	while (i < MAX_CLIENTS) {
		l2tp_client_t *c = &l2tp_client[i++];

		if (!c->active) {
			*c = l2tp_client_t();
			c->timeout = GetTicks() + 15000;
			c->clientIP = ip;
			c->active = true;
			return c;
		}
	}

	return NULL;
}

static void DisconnectFromServer(bool unexpected);
static void ClientReconnect(void);

#define ETHNET_LINK_REPEAT 5000 /* ms */

static void ClientSetRemoteLink(const bool up) {
	if (ethnetRemoteLink != up) LOG_MSG("ETHNET: The link is %s at the other end",up?"up":"down");
	ethnetRemoteLink = up;
}

struct ethnet_recv_t {
	double		due; /* when the network card has all of it, PIC_FullIndex(). Not used without a limit. */
	L2TPpacket	pkt;
};
static std::deque<ethnet_recv_t> ethnet_client_recv;

/* Link speed in bits per second, 0 = no limit. Like auto negotiation, the link runs at the highest speed that
 * the settings (ETHNET CONNECT, ETHNET STARTSERVER) and the network card can do. It is the same for all machines, as
 * with a cable between two or a hub, so nothing gets lost because it is sent too fast. If there is no setting, the emulated network card sends at its own speed and receives without a limit. */
#define ETHNET_SPEED_QUEUE 64 /* packets that wait if they come faster than the link can take them */

static uint32_t ethnetClientSpeed = 0; /* setting of the client */
static uint32_t ethnetServerSpeed = 0; /* setting of the server */
static uint32_t ethnetLinkSpeed = 0; /* negotiated */
static std::deque< std::vector<uint8_t> > ethnet_client_send; /* only used with a limit */

static uint32_t LowerSpeed(const uint32_t a,const uint32_t b) {
	if (a == 0) return b;
	if (b == 0) return a;
	return std::min(a,b);
}

static std::string SpeedToString(const uint32_t bps) {
	char tmp[48];

	if (bps == 0) return "full speed";
	if (bps >= 1000000u) snprintf(tmp,sizeof(tmp),"%g Mbit/s",bps/1000000.0);
	else snprintf(tmp,sizeof(tmp),"%g kbit/s",bps/1000.0);
	return tmp;
}

/* When the wire is free for the next packet, one for each direction */
struct ethnet_wire_t {
	double free_at = 0;

	/* the loop runs once in a millisecond, so this takes what starts in the next one */
	bool ready(void) const {
		return free_at < (double)PIC_FullIndex() + 1.0;
	}
	void take(const size_t len) { /* same time as in the NE2000 emulation: preamble, gap, CRC, data */
		free_at = std::max(free_at,(double)PIC_FullIndex()) + ((64.0 + 96.0 + 32.0 + (len * 8.0)) * 1000.0) / ethnetLinkSpeed;
	}
};

static ethnet_wire_t ethnet_wire_send,ethnet_wire_recv;

static void ClientSendQueued(void);

static bool ClientReceive(const uint32_t now);
uint32_t NE2K_GetCardSpeed(void);

/* Tells the server whether the network card here is in use
 * SLI [https://www.rfc-editor.org/info/rfc3931/#section-6.14] repeated because packets can get lost */
static void ClientSendLink(const uint32_t now) {
	UDPpacket outPacket;
	L2TPpacket pkt;

	if (ethnetLinkSent != ethnetLocalLink) LOG_MSG("ETHNET: Telling the server that the link is %s",ethnetLocalLink?"up":"down");
	ethnetLinkSent = ethnetLocalLink;
	ethnetLinkNext = now + ETHNET_LINK_REPEAT;

	pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).begin_control()
		.avp_message_type(AVP_CTRL_MSG_TYPE_SLI)
		.avp_local_session_id(l2tp_cli_session_id)
		.avp_remote_session_id(l2tp_svr_session_id)
		.avp_circuit_status(ethnetLinkSent);
	pkt.finishwrite().fillUDPpacket(/*&*/outPacket,UDPChannel);
	l2tp_ns++;
	SDLNet_UDP_Send(ethnetClientSocket, outPacket.channel, &outPacket);
}

static void ETHNET_ClientLoop(void) {
	uint32_t now = GetTicks();
	UDPpacket outPacket;
	L2TPpacket pkt;

	if (ethnetClientState != ETHNET_CLIENT_CONNECTED) {
		ClientReconnect();
		return;
	}

	if (now >= l2tp_cli_timeout) {
		LOG_MSG("ETHNET: Client timeout");
		DisconnectFromServer(true);
		return;
	}

	if (ethnetLinkSent != ethnetLocalLink || (int32_t)(now - ethnetLinkNext) >= 0) ClientSendLink(now);

	ClientSendQueued();
	if (ethnetClientState != ETHNET_CLIENT_CONNECTED) return;

	if (now >= l2tp_cli_hello) {
		l2tp_cli_hello = now + 2000 + ((int)rand() % 250);

		pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).begin_control().avp_message_type(AVP_CTRL_MSG_TYPE_HELLO);
		pkt.finishwrite().fillUDPpacket(/*&*/outPacket,UDPChannel);
		SDLNet_UDP_Send(ethnetClientSocket, outPacket.channel, &outPacket);

		LOG_MSG("ETHNET: Hello client to server");
	}

	/* This runs once in a millisecond. One packet each time is what a card for 10 Mbit/s can take, and it keeps its small
	 * receive buffer from running over. The rest waits in the socket. */
	const unsigned int max_packets = NE2K_GetCardSpeed() > 10000000u ? 32u : 1u;
	for (unsigned int i=0;i < max_packets;i++) {
		if (!ClientReceive(now) || ethnetClientState != ETHNET_CLIENT_CONNECTED) break;
	}
}

/* One packet from the server. False if there is none. */
static bool ClientReceive(const uint32_t now) {
	UDPpacket inPacket,outPacket;
	L2TPpacket pkt;
	Bits result;

	pkt.clear().fillUDPpacketForRecv(/*&*/inPacket,4096);
	result = SDLNet_UDP_Recv(ethnetClientSocket, &inPacket);
	if (result <= 0) return false;
	{
		bool ignore = true;

		pkt.didRecv(/*&*/inPacket);

		if (pkt.iscontrol) LOG_MSG("Client in: ctrl=%u ver=%u length=%u Ns=%u Nr=%u conn=%u myConnection=%u theirConnection=%u messagetype=%u",
			pkt.iscontrol,pkt.ver,pkt.length,pkt.Ns,pkt.Nr,pkt.connection_id(),
			l2tp_cli_control_connection_id,l2tp_svr_control_connection_id,pkt.avp_message_type());

		if (pkt.iscontrol) {
			L2TPpacket resp;

			if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_StopCCN && l2tp_cli_control_connection_id == pkt.connection_id()) {
				LOG_MSG("ETHNET: The server was stopped");
				DisconnectFromServer(true);
				return false;
			}

			if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_SLI && l2tp_cli_control_connection_id == pkt.connection_id()) {
				ClientSetRemoteLink(pkt.avp_circuit_status_active(ethnetRemoteLink));
				if (pkt.recv_lookup_avp(AVP_CTRL_TX_CONNECT_SPEED)) ClientSetSpeed(pkt.avp_connect_speed());
			}

			if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_HELLO) {
				if (l2tp_cli_control_connection_id == pkt.connection_id()) {
					if (now < l2tp_cli_hello_accept) ignore = true;/*avoid HELLO storms*/
					l2tp_cli_hello_accept = GetTicks() + 500;
					ignore = false;
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_ACK) {
				ignore = true;
			}
			else {
				if (l2tp_cli_control_connection_id == pkt.connection_id()) {
					ignore = false;
				}
			}

			if (resp.write == 0 && !ignore) { /* ACK */
				pkt.clear()
					.setseq(/*Ns=*/pkt.Nr,/*Nr=*/pkt.Ns+1u)
					.connection_id(l2tp_svr_control_connection_id)
					.begin_control()
					.avp_message_type(AVP_CTRL_MSG_TYPE_ACK)
					.finishwrite()
					.fillUDPpacket(/*&*/outPacket,UDPChannel);
				result = SDLNet_UDP_Send(ethnetClientSocket, outPacket.channel, &outPacket);
			}
		}
		else if (pkt.isdata) {
			if (l2tp_cli_session_id && pkt.session_id() == l2tp_cli_session_id) {
				size_t sz = pkt.canread();
				if (sz >= 14) {
					unsigned char *r = pkt.readptr(),*rf = pkt.readfence();

					/* bytes 0-5: destination Ethernet MAC
					 * bytes 6-11: source Ethernet MAC
					 * bytes 12-13: EtherType (or length if less than 1536) */
					LOG(LOG_MISC,LOG_DEBUG)("Client: Incoming data packet ofs=%u len=%u dest=%02X:%02X:%02X:%02X:%02X:%02X src=%02X:%02X:%02X:%02X:%02X:%02X type=0x%04x",
						(unsigned int)pkt.read,
						(unsigned int)(rf-r),
						r[0],r[1],r[2],r[3],r[4],r[5],
						r[6],r[7],r[8],r[9],r[10],r[11],
						be16toh(*((uint16_t*)(r+12))));

					if (ethnet_client_recv.size() < (ethnetLinkSpeed ? ETHNET_SPEED_QUEUE : 256u)) {
						double due = 0;
						if (ethnetLinkSpeed) { /* the card at the other end began to send it now */
							ethnet_wire_recv.take(size_t(rf-r));
							due = ethnet_wire_recv.free_at;
						}
						ethnet_client_recv.push_back({due,std::move(pkt)});
						pkt.clear();
					}
					else {
						LOG_MSG("Client: Receive buffer overrun");
					}
				}
			}
		}

		l2tp_cli_timeout = GetTicks() + 15000;
		l2tp_cli_hello = GetTicks() + 3000;
	}
	return true;
}

bool NE2K_IsInit(void);
bool NE2K_GetMacAddress(unsigned char *buf);

/* Status of the link for a client: up if another client has its network card in use. For two machines this is
 * like a cable between them. */
static bool ServerLinkForClient(const l2tp_client_t &c) {
	static const l2tp_ethernet_mac_addr_t nomac;

	for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
		const l2tp_client_t &o = l2tp_client[ci];
		if (&o == &c || !o.active || !o.ethpkt_ok || !o.link_up) continue;
		/* the old connection of the same machine, if it had to connect again */
		if (!memcmp(o.their_mac_address.a,c.their_mac_address.a,6) && memcmp(o.their_mac_address.a,nomac.a,6)) continue;
		return true;
	}

	return false;
}

/* The link speed for all clients */
static uint32_t ServerLinkSpeed(void) {
	uint32_t speed = ethnetServerSpeed;

	for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
		if (l2tp_client[ci].active && l2tp_client[ci].ethpkt_ok) speed = LowerSpeed(speed,l2tp_client[ci].speed);
	}

	return speed;
}

static bool ServerReceive(const uint32_t now);

static void ETHNET_ServerLoop() {
	uint32_t now = GetTicks();
	UDPpacket outPacket;
	L2TPpacket pkt;

	if (now >= ethnetServerTimeoutCheck) {
		for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
			struct l2tp_client_t *c = &l2tp_client[ci];
			if (c->active) {
				if (now >= c->timeout) {
					LOG_MSG("ETHNET: Server client timeout");
					c->active = false;
				}
				else if (now >= c->hello) {
					c->hello = now + 3000.0 + ((int)rand() % 250);

					// FIXME: Needs to use Ns = Last Nr from client
					pkt.clear()
						.setseq(/*Ns=*/0,/*Nr=*/0)
						.connection_id(c->their_control_connection_id)
						.begin_control()
						.avp_message_type(AVP_CTRL_MSG_TYPE_HELLO)
						.finishwrite()
						.fillUDPpacket(/*&*/outPacket,UDPChannel);
					outPacket.address = c->clientIP;
					SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);

					LOG_MSG("ETHNET: Hello server to client");
				}
			}
		}

		const uint32_t speed = ServerLinkSpeed();
		for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
			struct l2tp_client_t &c = l2tp_client[ci];
			if (!c.active || !c.ethpkt_ok) continue;

			const bool up = ServerLinkForClient(c);
			if (up == c.link_sent && speed == c.speed_sent && (int32_t)(now - c.link_next) < 0) continue;
			c.link_sent = up;
			c.speed_sent = speed;
			c.link_next = now + ETHNET_LINK_REPEAT;

			/* SLI [https://www.rfc-editor.org/info/rfc3931/#section-6.14] repeated because packets can get lost */
			pkt.clear().setseq(/*Ns=*/0,/*Nr=*/0).connection_id(c.their_control_connection_id).begin_control()
				.avp_message_type(AVP_CTRL_MSG_TYPE_SLI)
				.avp_local_session_id(c.my_session_id)
				.avp_remote_session_id(c.their_session_id)
				.avp_circuit_status(up)
				.avp_connect_speed(speed)
				.finishwrite().fillUDPpacket(/*&*/outPacket,-1);
			outPacket.address = c.clientIP;
			SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
		}

		ethnetServerTimeoutCheck = now + 100.0;
	}

	for (unsigned int i=0;i < 128;i++) {
		if (!ServerReceive(now)) break;
		if (now >= ethnetServerTimeoutCheck) break; /* a link has changed: the others hear about it before the next frame */
	}
}

/* One packet from a client. False if there is none. */
static bool ServerReceive(const uint32_t now) {
	UDPpacket inPacket,outPacket;
	L2TPpacket pkt;
	Bits result;

	pkt.clear().fillUDPpacketForRecv(/*&*/inPacket,4096);
	result = SDLNet_UDP_Recv(ethnetServerSocket, &inPacket);
	if (result <= 0) return false;
	{
		pkt.didRecv(/*&*/inPacket);

		struct l2tp_client_t *c = lookup_client(inPacket.address,pkt);
		bool disconnect = false;
		bool ignore = true;

		if (pkt.iscontrol) LOG_MSG("Server in: ctrl=%u data=%u ver=%u length=%u Ns=%u Nr=%u conn=%u knownConnection=%u myConnection=%u theirConnection=%u messagetype=%u session_id=%u mysession=%u theirsession=%u ofs=%u",
			pkt.iscontrol,pkt.isdata,pkt.ver,pkt.length,pkt.Ns,pkt.Nr,pkt.connection_id(),c?1:0,
			c?c->my_control_connection_id:0,c?c->their_control_connection_id:0,pkt.avp_message_type(),
			pkt.session_id(),c?c->my_session_id:0,c?c->their_session_id:0,(unsigned int)pkt.read);

		if (pkt.iscontrol) {
			L2TPpacket resp;

			if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_SCCRQ) {
				uint32_t sfc = pkt.avp_framing_caps();
				uint32_t accid = pkt.avp_assigned_control_connection_id();
				std::vector<uint16_t> got_pscl;
				bool can_ethernet = false;

				pkt.get_avp_pseudowire_capabilities_list(got_pscl);
				for (const auto &pw : got_pscl) {
					if (pw == 0x0005/*ethernet*/)
						can_ethernet = true;
				}

				/* create new connection only for SCCRQ */
				if (c == NULL) c = new_client(inPacket.address,pkt);

				ignore = false;
				if ((sfc&3) && pkt.connection_id() == 0 && accid != 0 && c && can_ethernet) {
					std::vector<uint16_t> pscl = {0x0005/*ethernet*/};
					bool has_my_mac = false;
					bool has_their_mac = pkt.avp_get_dosbox_mac_address(c->their_mac_address);

					if (NE2K_IsInit()) {
						if (NE2K_GetMacAddress(c->my_mac_address.a)) {
							has_my_mac = true;
						}
					}

					c->their_control_connection_id = accid;
					if (c->my_control_connection_id == 0) c->my_control_connection_id = (uint32_t)rand()*rand();
					pkt.clear()
						.setseq(/*Ns=*/pkt.Nr,/*Nr=*/pkt.Ns+1u)
						.connection_id(c->their_control_connection_id)
						.begin_control()
						.avp_message_type(AVP_CTRL_MSG_TYPE_SCCRP)
						.avp_assigned_control_connection_id(c->my_control_connection_id)
						.avp_vendor_name("DOSBox-X")
						.avp_pseudowire_capabilities_list(pscl)
						.avp_framing_caps(3);/*A=1 S=1*/
					if (has_my_mac)
						pkt.avp_dosbox_mac_address(c->my_mac_address);
					pkt.finishwrite()
						.fillUDPpacket(/*&*/outPacket,UDPChannel);
					outPacket.address = inPacket.address;
					result = SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);

					LOG_MSG("Server: SCCRQ hasmymac=%u hastheirmac=%u my_mac=%02X:%02X:%02X:%02X:%02X:%02X their_mac=%02X:%02X:%02X:%02X:%02X:%02X",
						has_my_mac,
						has_their_mac,
						c->my_mac_address.a[0],
						c->my_mac_address.a[1],
						c->my_mac_address.a[2],
						c->my_mac_address.a[3],
						c->my_mac_address.a[4],
						c->my_mac_address.a[5],
						c->their_mac_address.a[0],
						c->their_mac_address.a[1],
						c->their_mac_address.a[2],
						c->their_mac_address.a[3],
						c->their_mac_address.a[4],
						c->their_mac_address.a[5]);
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_ICRQ) {
				uint32_t myid = pkt.avp_remote_session_id();
				uint32_t theirid = pkt.avp_local_session_id();
				std::vector<uint16_t> got_pscl;
				bool can_ethernet = false;

				pkt.get_avp_pseudowire_capabilities_list(got_pscl);
				for (const auto &pw : got_pscl) {
					if (pw == 0x0005/*ethernet*/)
						can_ethernet = true;
				}

				ignore = false;
				if (c && c->my_control_connection_id == pkt.connection_id() && can_ethernet && myid && theirid) {
					std::vector<uint16_t> pscl = {0x0005/*ethernet*/};

					c->speed = pkt.avp_connect_speed();
					c->speed_sent = LowerSpeed(ServerLinkSpeed(),c->speed);
					c->link_up = pkt.avp_circuit_status_active(/*if missing*/true);
					c->my_session_id = myid;
					c->their_session_id = theirid;

					pkt.clear()
						.setseq(/*Ns=*/pkt.Nr,/*Nr=*/pkt.Ns+1u)
						.connection_id(c->their_control_connection_id)
						.begin_control()
						.avp_message_type(AVP_CTRL_MSG_TYPE_ICRP)
						.avp_local_session_id(c->my_session_id)
						.avp_remote_session_id(c->their_session_id)
						.avp_vendor_name("DOSBox-X")
						.avp_pseudowire_capabilities_list(pscl)
						.avp_circuit_status(ServerLinkForClient(*c),/*new*/true)
						.avp_connect_speed(c->speed_sent)
						.finishwrite()
						.fillUDPpacket(/*&*/outPacket,UDPChannel);
					outPacket.address = inPacket.address;
					result = SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_ICCN) {
				if (c && c->my_control_connection_id == pkt.connection_id()) {
					c->ethpkt_ok = true;
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_SLI) {
				if (c && c->my_control_connection_id == pkt.connection_id()) {
					const bool up = pkt.avp_circuit_status_active(c->link_up);

					if (c->link_up != up) {
						LOG_MSG("ETHNET: Client %02X:%02X:%02X:%02X:%02X:%02X says that its link is %s",
							CONVIPX(c->their_mac_address.a),up?"up":"down");
						ethnetServerTimeoutCheck = now; /* tell the others now */
					}
					c->link_up = up;
					ignore = false;
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_HELLO) {
				if (c && c->my_control_connection_id == pkt.connection_id()) {
					if (now < c->hello_accept) ignore = true;/*avoid HELLO storms*/
					c->hello_accept = GetTicks() + 500;
					ignore = false;
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_StopCCN) {
				if (c && c->my_control_connection_id == pkt.connection_id()) {
					/* client wishes to tear down control connection and sessions */
					LOG_MSG("Server: Client wants to disconnect");
					disconnect = true;
					ignore = false;
				}
			}
			else if (pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_ACK) {
				ignore = true;
			}
			else {
				if (c && c->my_control_connection_id == pkt.connection_id()) {
					ignore = false;
				}
			}

			if (resp.write == 0 && !ignore) { /* ACK, no AVPs */
				pkt.clear()
					.setseq(/*Ns=*/pkt.Nr,/*Nr=*/pkt.Ns+1u)
					.connection_id(c?c->their_control_connection_id:0)
					.begin_control()
					.avp_message_type(AVP_CTRL_MSG_TYPE_ACK)
					.finishwrite()
					.fillUDPpacket(/*&*/outPacket,UDPChannel);
				outPacket.address = inPacket.address;
				result = SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
			}

			if (disconnect) {
				c->ethpkt_ok = false;
				c->active = false;
			}
		}
		else if (pkt.isdata) {
			if (c && c->my_session_id && pkt.session_id() == c->my_session_id) {
				size_t sz = pkt.canread();
				if (sz >= 14) {
					unsigned char *r = pkt.readptr(),*rf = pkt.readfence();

					/* bytes 0-5: destination Ethernet MAC
					 * bytes 6-11: source Ethernet MAC
					 * bytes 12-13: EtherType (or length if less than 1536) */
					LOG(LOG_MISC,LOG_DEBUG)("Server: Incoming data packet ofs=%u len=%u dest=%02X:%02X:%02X:%02X:%02X:%02X src=%02X:%02X:%02X:%02X:%02X:%02X type=0x%04x",
						(unsigned int)pkt.read,
						(unsigned int)(rf-r),
						r[0],r[1],r[2],r[3],r[4],r[5],
						r[6],r[7],r[8],r[9],r[10],r[11],
						be16toh(*((uint16_t*)(r+12))));

					/* [https://en.wikipedia.org/wiki/Multicast_address#Ethernet] */
					/* "Ethernet frames with a value of 1 in the least-significant bit of the first octet[c]
					 * of the destination MAC address are treated as multicast frames and are flooded to all
					 * points on the network. While frames with ones in all bits of the destination address
					 * (FF-FF-FF-FF-FF-FF) are sometimes referred to as broadcasts, Ethernet generally does
					 * not distinguish between multicast and broadcast frames." */
					bool dst_is_broadcast = !!(r[0]&1);

					if (dst_is_broadcast) {
						for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
							struct l2tp_client_t &c = l2tp_client[ci];
							if (c.active && c.ethpkt_ok) {
								/* don't send it back! */
								if (!memcmp(c.their_mac_address.a,r+6,6)) continue;

								pkt.write = pkt.length;
								pkt.session_id(c.their_session_id).rewrite_session_id().fillUDPpacket(/*&*/outPacket,UDPChannel);
								outPacket.address = c.clientIP;
								result = SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
								LOG(LOG_MISC,LOG_DEBUG)("Server: Relaying packet to connection=%u theirconnection=%u",
									ci,c.their_control_connection_id);
							}
						}
					}
					else {
						for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
							struct l2tp_client_t &c = l2tp_client[ci];
							if (c.active && c.ethpkt_ok) {
								if (!memcmp(c.their_mac_address.a,r,6)) {
									pkt.write = pkt.length;
									pkt.session_id(c.their_session_id).rewrite_session_id().fillUDPpacket(/*&*/outPacket,UDPChannel);
									outPacket.address = c.clientIP;
									result = SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
									LOG(LOG_MISC,LOG_DEBUG)("Server: Relaying packet to connection=%u theirconnection=%u",
										ci,c.their_control_connection_id);
									/* no break: a client that lost the connection and connected again
									 * is listed twice until the old connection times out */
								}
							}
						}
					}
				}
			}
		}

		if (c) {
			c->timeout = GetTicks() + 15000;
			c->hello = GetTicks() + 4000;
		}
	}
	return true;
}

void ETHNET_StopServer() {
	/* let the clients know, or they notice only when nothing comes from the server for some time */
	for (unsigned int ci=0;ci < SOCKETTABLESIZE;ci++) {
		struct l2tp_client_t &c = l2tp_client[ci];
		if (c.active) {
			UDPpacket outPacket;
			L2TPpacket pkt;

			pkt.clear().setseq(/*Ns=*/0,/*Nr=*/0).connection_id(c.their_control_connection_id).begin_control()
				.avp_message_type(AVP_CTRL_MSG_TYPE_StopCCN)
				.finishwrite().fillUDPpacket(/*&*/outPacket,-1);
			outPacket.address = c.clientIP;
			SDLNet_UDP_Send(ethnetServerSocket, -1, &outPacket);
			c.active = false;
		}
	}

	TIMER_DelTickHandler(&ETHNET_ServerLoop);
	SDLNet_UDP_Close(ethnetServerSocket);
}

bool ETHNET_StartServer(uint16_t portnum) {
	uint16_t i;

	if(!SDLNet_ResolveHost(&ethnetServerIp, NULL, portnum)) {
		//serverSocketSet = SDLNet_AllocSocketSet(SOCKETTABLESIZE);
		ethnetServerSocket = SDLNet_UDP_Open(portnum);
		if(!ethnetServerSocket) return false;

		for(i=0;i<SOCKETTABLESIZE;i++) l2tp_client[i].active = false;

		TIMER_AddTickHandler(&ETHNET_ServerLoop);
		return true;
	}
	return false;
}

static void ClientCloseSocket(void) {
	SDLNet_UDP_Close(ethnetClientSocket);
	ethnetClientSocket = NULL;
	ethnetClientState = ETHNET_CLIENT_IDLE;
}

/* Start to connect to the server at ethnetServConnIp: open the socket and send the first message (SCCRQ).
 * ClientHandshake() does the rest, this function does not wait. */
static bool ClientStart(void) {
	int numsent;
	UDPpacket regPacket={0};

	// Select an anonymous UDP port
	ethnetClientSocket = SDLNet_UDP_Open(0);
	if(!ethnetClientSocket) {
		LOG_MSG("ETHNET: Unable to open socket");
		return false;
	}

	std::vector<uint16_t> pscl = {0x0005/*ethernet*/};
	L2TPpacket pkt;

	// Bind UDP port to address to channel
	UDPChannel = SDLNet_UDP_Bind(ethnetClientSocket,-1,&ethnetServConnIp);

	l2tp_ns = 0;
	l2tp_nr = 0;
	l2tp_cli_control_connection_id = (uint32_t)(rand()*rand());
	l2tp_svr_control_connection_id = 0;
	l2tp_cli_mac_addr = l2tp_ethernet_mac_addr_t();
	l2tp_svr_mac_addr = l2tp_ethernet_mac_addr_t();
	l2tp_cli_session_id = 0;
	l2tp_svr_session_id = 0;
	l2tp_cli_router_id = (uint32_t)(rand()*rand());
	l2tp_svr_router_id = 0;
	l2tp_cli_hello = 0;
	l2tp_cli_timeout = 0;
	l2tp_ethpkt_ok = false;

	bool has_mac = false;
	if (NE2K_IsInit()) {
		if (NE2K_GetMacAddress(l2tp_cli_mac_addr.a)) {
			has_mac = true;
		}
	}

	/* SCCRQ [https://www.rfc-editor.org/info/rfc3931/#section-6.1] */
	/* [https://www.rfc-editor.org/info/rfc3931/#section-5.4.1] */
	/* [https://www.rfc-editor.org/info/rfc3931/#section-3.1] */
	/* [https://www.rfc-editor.org/info/rfc2661/] Assigned Tunnel ID because xl2tpd doesn't know the control connection ID tag */
	pkt.clear().connection_id(0).setseq(l2tp_ns,l2tp_nr).begin_control()
		.avp_message_type(AVP_CTRL_MSG_TYPE_SCCRQ)
		.avp_assigned_control_connection_id(l2tp_cli_control_connection_id)
		.avp_framing_caps(3)/*A=1 S=1*/
		.avp_router_id(l2tp_cli_router_id)
		.avp_pseudowire_capabilities_list(pscl)
		.avp_vendor_name("DOSBox-X");
	{/*Host Name*/
		uint32_t r1=(uint32_t)(rand()*rand());
		uint32_t r2=(uint32_t)(rand()*rand());
		char tmp[128];
		// FIXME: What would be more appropriate?
		snprintf(tmp,sizeof(tmp),"DOSBox-X.%u,%u",(unsigned int)r1,(unsigned int)r2);
		pkt.avp_host_name(tmp);
	}
	if (has_mac) pkt.avp_dosbox_mac_address(l2tp_cli_mac_addr);
	pkt.finishwrite().fillUDPpacket(/*&*/regPacket,UDPChannel);
	LOG_MSG("ETHNET: Starting L2TP with assigned ctrlconnid=%u hasmac=%u MAC=%02X:%02X:%02X:%02X:%02X:%02X",
		l2tp_cli_control_connection_id,
		has_mac,
		l2tp_cli_mac_addr.a[0],
		l2tp_cli_mac_addr.a[1],
		l2tp_cli_mac_addr.a[2],
		l2tp_cli_mac_addr.a[3],
		l2tp_cli_mac_addr.a[4],
		l2tp_cli_mac_addr.a[5]);
	l2tp_ns++;
	numsent = SDLNet_UDP_Send(ethnetClientSocket, regPacket.channel, &regPacket);
	if(!numsent) {
		LOG_MSG("ETHNET: Unable to connect to server: %s", SDLNet_GetError());
		ClientCloseSocket();
		return false;
	}

	ethnetClientState = ETHNET_CLIENT_WAIT_SCCRP;
	ethnetClientStart = GetTicks();
	return true;
}

/* Continue to connect. Does not wait. Returns 0 if not finished, 1 if connected, -1 if it failed (socket closed) */
static int ClientHandshake(const uint32_t timeout) {
	std::vector<uint16_t> pscl = {0x0005/*ethernet*/};
	std::vector<uint16_t> got_pscl;
	bool can_ethernet = false;
	UDPpacket regPacket={0};
	L2TPpacket pkt;

	if ((GetTicks() - ethnetClientStart) > timeout) {
		LOG_MSG("ETHNET: Timeout connecting to server");
		ClientCloseSocket();
		return -1;
	}

	pkt.clear().fillUDPpacketForRecv(/*&*/regPacket,4096);
	if (SDLNet_UDP_Recv(ethnetClientSocket, &regPacket) <= 0) return 0;

	/* Ns should match the Nr we sent */
	pkt.didRecv(/*&*/regPacket);
	LOG_MSG("In: ctrl=%u ver=%u length=%u Ns=%u Nr=%u conn=%u NsExpect=%u mt=%u",
		pkt.iscontrol,pkt.ver,pkt.length,pkt.Ns,pkt.Nr,pkt.connection_id(),l2tp_nr,pkt.avp_message_type());
	if (!pkt.iscontrol) return 0;

	pkt.get_avp_pseudowire_capabilities_list(got_pscl);
	for (const auto &pw : got_pscl) {
		if (pw == 0x0005/*ethernet*/)
			can_ethernet = true;
	}

	if (ethnetClientState == ETHNET_CLIENT_WAIT_SCCRP && pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_SCCRP) {
		/* SCCRP [https://www.rfc-editor.org/info/rfc3931/#section-6.2] */
		uint32_t sfc = pkt.avp_framing_caps();
		uint32_t accid = pkt.avp_assigned_control_connection_id();

		LOG_MSG("framing_caps: svr(just recv)=%u",sfc);
		LOG_MSG("assigned_control_connection_id: svr(just recv)=%u",accid);
		LOG_MSG("pseudowire can ethernet: %u",can_ethernet);
		if (!(sfc && accid && can_ethernet)) {
			LOG_MSG("ETHNET: Failed to connect to server");
			ClientCloseSocket();
			return -1;
		}
		l2tp_svr_control_connection_id = accid;
		l2tp_nr++;

		/* SCCCN [https://www.rfc-editor.org/info/rfc3931/#section-6.3] */
		pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).setseq(l2tp_ns,l2tp_nr).begin_control()
			.avp_message_type(AVP_CTRL_MSG_TYPE_SCCCN);
		pkt.finishwrite().fillUDPpacket(/*&*/regPacket,UDPChannel);
		LOG_MSG("ETHNET: Completing L2TP with assigned ctrlconnid=%u",
			l2tp_cli_control_connection_id);
		l2tp_ns++;
		if(!SDLNet_UDP_Send(ethnetClientSocket, regPacket.channel, &regPacket)) {
			LOG_MSG("ETHNET: Unable to connect to server: %s", SDLNet_GetError());
			ClientCloseSocket();
			return -1;
		}

		/* ICRQ [https://www.rfc-editor.org/info/rfc3931/#section-6.6] */
		l2tp_cli_session_id = (uint32_t)rand()*rand();
		l2tp_svr_session_id = (uint32_t)rand()*rand();
		pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).setseq(l2tp_ns,l2tp_nr).begin_control()
			.avp_message_type(AVP_CTRL_MSG_TYPE_ICRQ)
			.avp_local_session_id(l2tp_cli_session_id)
			.avp_remote_session_id(l2tp_svr_session_id)
			.avp_pseudowire_capabilities_list(pscl)
			.avp_circuit_status(ethnetLocalLink,/*new*/true)
			.avp_connect_speed(ethnetClientSpeed)
			.avp_vendor_name("DOSBox-X");
		pkt.finishwrite().fillUDPpacket(/*&*/regPacket,UDPChannel);
		LOG_MSG("ETHNET: Starting L2TP call with assigned ctrlconnid=%u local_session=%u remote_session=%u",
			l2tp_cli_control_connection_id,l2tp_cli_session_id,l2tp_svr_session_id);
		l2tp_ns++;
		if(!SDLNet_UDP_Send(ethnetClientSocket, regPacket.channel, &regPacket)) {
			LOG_MSG("ETHNET: Unable to connect to server: %s", SDLNet_GetError());
			ClientCloseSocket();
			return -1;
		}
		ethnetClientState = ETHNET_CLIENT_WAIT_ICRP;
	}
	else if (ethnetClientState == ETHNET_CLIENT_WAIT_ICRP && pkt.avp_message_type() == AVP_CTRL_MSG_TYPE_ICRP) {
		/* ICRP [https://www.rfc-editor.org/info/rfc3931/#section-6.7] */
		uint32_t theirid = pkt.avp_local_session_id();
		uint32_t myid = pkt.avp_remote_session_id();
		const bool remotelink = pkt.avp_circuit_status_active(/*if missing, server is an older version*/true);
		const uint32_t speed = pkt.avp_connect_speed();

		LOG_MSG("remote (client) session id: svr(just recv)=%u",myid);
		LOG_MSG("local (server) session id: svr(just recv)=%u",theirid);
		LOG_MSG("pseudowire can ethernet: %u",can_ethernet);
		if (!(myid && theirid && can_ethernet && myid == l2tp_cli_session_id && theirid == l2tp_svr_session_id)) {
			LOG_MSG("ETHNET: Failed to connect to server");
			ClientCloseSocket();
			return -1;
		}
		l2tp_nr++;

		/* ICCN [https://www.rfc-editor.org/info/rfc3931/#section-6.8] */
		pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).setseq(l2tp_ns,l2tp_nr).begin_control()
			.avp_message_type(AVP_CTRL_MSG_TYPE_ICCN)
			.avp_local_session_id(l2tp_cli_session_id)
			.avp_remote_session_id(l2tp_svr_session_id);
		pkt.finishwrite().fillUDPpacket(/*&*/regPacket,UDPChannel);
		LOG_MSG("ETHNET: Completing L2TP call with assigned ctrlconnid=%u",
			l2tp_cli_control_connection_id);
		l2tp_ns++;
		if(!SDLNet_UDP_Send(ethnetClientSocket, regPacket.channel, &regPacket)) {
			LOG_MSG("ETHNET: Unable to connect to server: %s", SDLNet_GetError());
			ClientCloseSocket();
			return -1;
		}

		LOG_MSG("ETHNET: Connected to server.");

		l2tp_cli_hello = GetTicks() + 3000;
		l2tp_cli_timeout = GetTicks() + 15000;

		l2tp_ethpkt_ok = true;
		ethnet_client_recv.clear();
		ethnetClientState = ETHNET_CLIENT_CONNECTED;
		ClientSetRemoteLink(remotelink);
		ethnet_client_send.clear();
		ethnetLinkSpeed = 0;
		ClientSetSpeed(speed);
		ethnetLinkNext = GetTicks(); /* tell the server now, it may have changed */
		incomingPacket.connected = true;
		return 1;
	}

	return 0;
}

/* The server tells the speed that was negotiated. An older version does not, then the setting counts. */
static void ClientSetSpeed(uint32_t speed) {
	speed = LowerSpeed(speed,ethnetClientSpeed);
	if (speed) speed = std::min(speed,NE2K_GetCardSpeed());
	if (ethnetLinkSpeed == speed) return;

	ethnetLinkSpeed = speed;
	ethnet_wire_send = ethnet_wire_recv = ethnet_wire_t();
	for (auto &r : ethnet_client_recv) r.due = 0;
	LOG_MSG("ETHNET: Link speed: %s",SpeedToString(speed).c_str());
}

/* ETHNET CONNECT. Waits for the result. */
static bool ConnectToServer(char const *strAddr) {
	int result;

	if(SDLNet_ResolveHost(&ethnetServConnIp, strAddr, (uint16_t)udpPort)) {
		LOG_MSG("ETHNET: Unable resolve connection to server");
		return false;
	}

	if(!ClientStart()) return false;
	while((result=ClientHandshake(5000)) == 0) CALLBACK_Idle();
	if(result < 0) return false;

	TIMER_AddTickHandler(&ETHNET_ClientLoop);
	return true;
}

/* Wait 1 to 3 seconds before the next attempt to reconnect */
static void ClientScheduleReconnect(void) {
	/* rand() alone is the same in instances that were started in the same second */
	const uint32_t us = (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	const uint32_t wait = 1000u + (((uint32_t)rand() ^ us) % 2001u);

	ethnetClientState = ETHNET_CLIENT_RECONNECT_WAIT;
	ethnetClientStart = GetTicks() + wait;
	LOG_MSG("ETHNET: Next attempt to reconnect to the server in %u ms", (unsigned int)wait);
}

/* Called from ETHNET_ClientLoop() while there is no connection */
static void ClientReconnect(void) {
	if(ethnetClientState == ETHNET_CLIENT_RECONNECT_WAIT) {
		if((int32_t)(GetTicks() - ethnetClientStart) < 0) return;

		LOG_MSG("ETHNET: Reconnecting to server at %d.%d.%d.%d port %d", CONVIP(ethnetServConnIp.host), SDLNet_Read16(&ethnetServConnIp.port));
		if(!ClientStart()) ClientScheduleReconnect();
	}
	else {
		const int result = ClientHandshake(3000);

		if(result > 0) LOG_MSG("ETHNET: Reconnected to server");
		else if(result < 0) ClientScheduleReconnect();
	}
}

static void ClientStopCCN(void) {
	if (incomingPacket.connected) {
		UDPpacket regPacket={0};
		L2TPpacket pkt;
		pkt.clear().setseq(l2tp_ns,l2tp_nr).connection_id(l2tp_svr_control_connection_id).setseq(l2tp_ns,l2tp_nr).begin_control()
			.avp_message_type(AVP_CTRL_MSG_TYPE_StopCCN);
		pkt.finishwrite().fillUDPpacket(/*&*/regPacket,UDPChannel);
		LOG_MSG("ETHNET: Client sending StopCCN to server");
		l2tp_ns++;
		SDLNet_UDP_Send(ethnetClientSocket, regPacket.channel, &regPacket);
	}
}

/* If the connection was lost (unexpected), ETHNET_ClientLoop() connects again in the background.
 * Otherwise this ends the connection, or the attempts to connect again. */
static void DisconnectFromServer(bool unexpected) {
	if(ethnetClientState == ETHNET_CLIENT_IDLE) return;

	l2tp_ethpkt_ok = false;
	ethnetRemoteLink = false;
	ethnetLinkSpeed = 0;
	ethnet_client_recv.clear();
	ethnet_client_send.clear();
	if(incomingPacket.connected && !unexpected) ClientStopCCN(); // Let the server know!
	incomingPacket.connected = false;
	if(ethnetClientSocket) ClientCloseSocket();

	if(unexpected) {
		LOG_MSG("ETHNET: Connection to the server lost");
		ClientScheduleReconnect();
	}
	else {
		ethnetClientState = ETHNET_CLIENT_IDLE;
		TIMER_DelTickHandler(&ETHNET_ClientLoop);
	}
}

void EthnetEthernetConnection::GetPackets(std::function<void(const uint8_t*, int)> callback)
{
	while (!ethnet_client_recv.empty() && (ethnetLinkSpeed == 0 || ethnet_client_recv.front().due <= (double)PIC_FullIndex())) {
		L2TPpacket pkt = std::move(ethnet_client_recv.front().pkt);
		ethnet_client_recv.pop_front();

		unsigned char *r = pkt.readptr(),*rf = pkt.readfence();
		if (r < rf) callback((const uint8_t*)r,(int)(rf-r));
	}
}

bool EthnetEthernetConnection::IsTunnelConnected() const
{
	return l2tp_ethpkt_ok && incomingPacket.connected;
}

bool EthnetEthernetConnection::IsLinkUp() const
{
	return IsTunnelConnected() && ethnetRemoteLink;
}

void EthnetEthernetConnection::SetLinkUp(bool up)
{
	ethnetLocalLink = up; /* ETHNET_ClientLoop() sends it */
}

uint32_t EthnetEthernetConnection::GetLinkSpeed() const
{
	return ethnetLinkSpeed;
}

static void ClientSendPacket(const uint8_t* packet, int len)
{
	if (l2tp_ethpkt_ok && len >= 14) {
		/* The first frame may come before ETHNET_ClientLoop() saw that the card runs. The other end has to know that
		 * the link is up before it gets the frame, or its answer is lost. */
		if (!ethnetLinkSent && ethnetClientState == ETHNET_CLIENT_CONNECTED) {
			ethnetLocalLink = true;
			ClientSendLink(GetTicks());
		}

		/* encapsulate into a data packet and send to server.
		 * packet data includes ethernet header */
		/* bytes 0-5: destination Ethernet MAC
		 * bytes 6-11: source Ethernet MAC
		 * bytes 12-13: EtherType (or length if less than 1536) */
		UDPpacket outPacket;
		L2TPpacket pkt;
		Bits result;

		pkt.clear()
			.session_id(l2tp_svr_session_id)
			.begin_data()
			.needs(len+64);
		{
			unsigned char *w = pkt.writeptr();//,*wf = pkt.writefence();
			memcpy(w,packet,len); w+=len;
			pkt.writeptrupdate(w);
		}
		pkt.finishwrite().fillUDPpacket(/*&*/outPacket,UDPChannel);
		result = SDLNet_UDP_Send(ethnetClientSocket, outPacket.channel, &outPacket);
		if (!result) DisconnectFromServer(true);

		LOG(LOG_MISC,LOG_DEBUG)("SendPacket ethlen=%u pktlen=%u",(unsigned int)len,(unsigned int)pkt.write);
	}
}

/* The network card sends no faster than the link, so its packets do not wait here. The IPX emulation does not know
 * about the speed. */
static void ClientSendQueued(void) {
	while (!ethnet_client_send.empty() && (ethnetLinkSpeed == 0 || ethnet_wire_send.ready())) {
		std::vector<uint8_t> pkt = std::move(ethnet_client_send.front());
		ethnet_client_send.pop_front();
		if (ethnetLinkSpeed) ethnet_wire_send.take(pkt.size());
		ClientSendPacket(pkt.data(),(int)pkt.size());
	}
}

void EthnetEthernetConnection::SendPacket(const uint8_t* packet, int len)
{
	if (ethnetLinkSpeed == 0) {
		ClientSendPacket(packet,len);
	}
	else if (len > 0) {
		if (ethnet_client_send.size() >= ETHNET_SPEED_QUEUE) {
			LOG_MSG("ETHNET: Packet dropped, the link is too slow");
			return;
		}
		ethnet_client_send.emplace_back(packet,packet+len);
		ClientSendQueued();
	}
}

class ETHNET : public Program {
public:
	/* -speed option. False if it is not valid. */
	bool GetSpeed(uint32_t &bps) {
		std::string val;

		bps = 0;
		if(cmd->FindString("-speed", val, /*remove*/true)) {
			char *e = NULL;
			double v = strtod(val.c_str(), &e);

			if(strcasecmp("full", val.c_str()) == 0) return true;
			if(strcasecmp("k", e) == 0) v *= 1000.0;
			else if(*e == 0 || strcasecmp("m", e) == 0) v *= 1000000.0;
			else v = 0;
			if(v >= 1000.0 && v <= 1000000000.0) {
				bps = (uint32_t)(v + 0.5);
				return true;
			}
		}
		else if(!cmd->FindExist("-speed")) {
			return true;
		}
		WriteOut("Link speed not valid.  Use a number in Mbit/s, or with K in kbit/s, or FULL.\n");
		return false;
	}

	void HelpSpeed(void) {
		WriteOut("The link speed is in Mbit/s, for example 10, 2 or 0.5, or in kbit/s, for example\n");
		WriteOut("56K.  The link runs at the lowest speed that is set in any of the connected\n");
		WriteOut("DOSBox-X sessions, at most 10 Mbit/s like the network card.  Default is FULL,\n");
		WriteOut("no limit.\n\n");
	}

	void HelpCommand(const char *helpStr) {
		// Help on connect command
		if(strcasecmp("connect", helpStr) == 0) {
			WriteOut("ETHNET CONNECT connects the emulated network card to an ETHNET server running on\n");
			WriteOut("another DOSBox-X session.  The default UDP port is 11701.\n\n");
			HelpSpeed();
			WriteOut("The syntax for ETHNET CONNECT is:\n\n");
			WriteOut("ETHNET CONNECT address <port> <-speed n>\n\n");
			return;
		}
		// Help on the disconnect command
		if(strcasecmp("disconnect", helpStr) == 0) {
			// TODO
			return;
		}
		// Help on the startserver command
		if(strcasecmp("startserver", helpStr) == 0) {
			WriteOut("ETHNET STARTSERVER starts an ETHNET server on this DOSBox-X session and connects\n");
			WriteOut("the emulated network card to it.  The default UDP port is 11701.\n\n");
			HelpSpeed();
			WriteOut("The syntax for ETHNET STARTSERVER is:\n\n");
			WriteOut("ETHNET STARTSERVER <port> <-speed n>\n\n");
			return;
		}
		// Help on the stop server command
		if(strcasecmp("stopserver", helpStr) == 0) {
			// TODO
			return;
		}
		// Help on the ping command
		if(strcasecmp("ping", helpStr) == 0) {
			// TODO
			return;
		}
		// Help on the status command
		if(strcasecmp("status", helpStr) == 0) {
			// TODO
			return;
		}
	}

	void Run(void) override
	{
		WriteOut("Ethernet tunneling utility for DOSBox-X\n\n");
		if(!cmd->GetCount()) {
			WriteOut("The syntax of this command is:\n\n");
			WriteOut("ETHNET [ CONNECT | DISCONNECT | STARTSERVER | STOPSERVER | PING | HELP |\n         STATUS ]\n\n");
			return;
		}

		if(cmd->FindCommand(1, temp_line, /*remove*/true)) {
			if(strcasecmp("help", temp_line.c_str()) == 0) {
				if(!cmd->FindCommand(1, temp_line, /*remove*/true)) {
					WriteOut("The following are valid ETHNET commands:\n\n");
					WriteOut("ETHNET CONNECT        ETHNET DISCONNECT       ETHNET STARTSERVER\n");
					WriteOut("ETHNET STOPSERVER     ETHNET PING             ETHNET STATUS\n\n");
					WriteOut("To get help on a specific command, type:\n\n");
					WriteOut("ETHNET HELP command\n\n");

				} else {
					HelpCommand(temp_line.c_str());
					return;
				}
				return;
			} 
			if(strcasecmp("startserver", temp_line.c_str()) == 0) {
				if(!isEthnetServer) {
					if(incomingPacket.connected) {
						WriteOut("ETHNET Tunneling Client already connected to another server.  Disconnect first.\n");
						return;
					}
					uint32_t speed;
					if(!GetSpeed(speed)) return;
					DisconnectFromServer(false); // stop reconnecting to another server
					ethnetServerSpeed = ethnetClientSpeed = speed;
					bool startsuccess;
					if(!cmd->FindCommand(1, temp_line, /*remove*/true)) {
						udpPort = 11701;
					} else {
						udpPort = (unsigned int)strtol(temp_line.c_str(), NULL, 10);
					}
					startsuccess = ETHNET_StartServer((uint16_t)udpPort);
					if(startsuccess) {
						WriteOut("ETHNET Tunneling Server started\n");
						isEthnetServer = true;
						ConnectToServer("localhost");
					} else {
						WriteOut("ETHNET Tunneling Server failed to start.\n");
						if(udpPort < 1024) WriteOut("Try a port number above 1024. See ETHNET HELP CONNECT on how to specify a port.\n");
					}
				} else {
					WriteOut("ETHNET Tunneling Server already started\n");
				}
				return;
			}
			if(strcasecmp("stopserver", temp_line.c_str()) == 0) {
				if(!isEthnetServer) {
					WriteOut("ETHNET Tunneling Server not running in this DOSBox-X session.\n");
				} else {
					isEthnetServer = false;
					DisconnectFromServer(false);
					ETHNET_StopServer();
					WriteOut("ETHNET Tunneling Server stopped.");
				}
				return;
			}
			if(strcasecmp("connect", temp_line.c_str()) == 0) {
				char strHost[1024];
				if(incomingPacket.connected) {
					WriteOut("ETHNET Tunneling Client already connected.\n");
					return;
				}
				uint32_t speed;
				if(!GetSpeed(speed)) return;
				if(!cmd->FindCommand(1, temp_line, /*remove*/true)) {
					WriteOut("ETHNET Server address not specified.\n");
					return;
				}
				strcpy(strHost, temp_line.c_str());
				DisconnectFromServer(false); // stop reconnecting to the previous server
				ethnetClientSpeed = speed;

				if(!cmd->FindCommand(1, temp_line, /*remove*/true)) {
					udpPort = 11701;
				} else {
					udpPort = (unsigned int)strtol(temp_line.c_str(), NULL, 10);
				}

				if(ConnectToServer(strHost)) {
					WriteOut("ETHNET Tunneling Client connected to server at %s.\n", strHost);
				} else {
					WriteOut("ETHNET Tunneling Client failed to connect to server at %s.\n", strHost);
				}
				return;
			}

			if(strcasecmp("disconnect", temp_line.c_str()) == 0) {
				if(ClientIsReconnecting()) {
					WriteOut("ETHNET Tunneling Client stopped reconnecting to server.\n");
					DisconnectFromServer(false);
					return;
				}
				if(!incomingPacket.connected) {
					WriteOut("ETHNET Tunneling Client not connected.\n");
					return;
				}
				// TODO: Send a packet to the server notifying of disconnect
				WriteOut("ETHNET Tunneling Client disconnected from server.\n");
				DisconnectFromServer(false);
				return;
			}

			if(strcasecmp("status", temp_line.c_str()) == 0) {
				WriteOut("ETHNET Tunneling Status:\n\n");
				WriteOut("Server status: ");
				if(isEthnetServer) WriteOut("ACTIVE\n"); else WriteOut("INACTIVE\n");
				WriteOut("Client status: ");
				if(incomingPacket.connected) {
					WriteOut("CONNECTED -- Server at %d.%d.%d.%d port %d\n", CONVIP(ethnetServConnIp.host), udpPort);
					WriteOut("Link status: %s here, %s at the other end\n", ethnetLocalLink?"UP":"DOWN", ethnetRemoteLink?"UP":"DOWN");
					WriteOut("Link speed: %s\n", SpeedToString(ethnetLinkSpeed).c_str());
				} else if(ClientIsReconnecting()) {
					WriteOut("CONNECTION LOST -- Reconnecting to server at %d.%d.%d.%d port %d\n", CONVIP(ethnetServConnIp.host), SDLNet_Read16(&ethnetServConnIp.port));
				} else {
					WriteOut("DISCONNECTED\n");
				}
				if(isEthnetServer) {
					WriteOut("List of active connections:\n\n");
					int i;
					IPaddress *ptrAddr;
					for(i=0;i<SOCKETTABLESIZE;i++) {
						if(ETHNET_isConnectedToServer(i,&ptrAddr)) {
							WriteOut("     %d.%d.%d.%d from port %d\n", CONVIP(ptrAddr->host), SDLNet_Read16(&ptrAddr->port));
						}
					}
					WriteOut("\n");
				}
				return;
			}

			if(strcasecmp("ping", temp_line.c_str()) == 0) {
				return;
			}
		}
	}
};

void ETHNET_ProgramStart(Program * * make) {
	*make=new ETHNET;
}

#endif
