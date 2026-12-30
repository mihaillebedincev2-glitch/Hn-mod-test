// Minimal stub so NetTransport.cpp can be syntax-checked on a non-Windows host.
// Mirrors the real winsock2 surface that the transport actually uses.
#pragma once
#include <cstdint>
#include <cstddef>
#include <sys/types.h>

typedef uintptr_t SOCKET;
#define INVALID_SOCKET ((SOCKET)~0)
#define SOCKET_ERROR (-1)
#define MAKEWORD(a, b) ((unsigned short)(((a) & 0xff) | (((b) & 0xff) << 8)))

struct in_addr { uint32_t s_addr; };
struct sockaddr { };
struct sockaddr_in { short sin_family; unsigned short sin_port; in_addr sin_addr; };
#define AF_INET 2
#define SOCK_DGRAM 2
#define IPPROTO_UDP 17
#define INADDR_ANY 0
#define SOL_SOCKET 1
#define SO_RCVTIMEO 1
#define INET_ADDRSTRLEN 16
typedef uint32_t DWORD;
typedef unsigned short u_short;

inline unsigned short htons(unsigned short v){return v;}
inline unsigned short ntohs(unsigned short v){return v;}
inline SOCKET socket(int,int,int){return 0;}
inline int bind(SOCKET, sockaddr*, int){return 0;}
inline int closesocket(SOCKET){return 0;}
inline int setsockopt(SOCKET,int,int,const char*,int){return 0;}
inline int recvfrom(SOCKET,char*,int,int,sockaddr*,int*){return 0;}
inline int sendto(SOCKET,const char*,int,int,sockaddr*,int){return 0;}
struct WSADATA { int x; };
inline int WSAStartup(unsigned short, WSADATA*){return 0;}
