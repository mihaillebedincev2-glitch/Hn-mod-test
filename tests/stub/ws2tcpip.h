#pragma once
#include <winsock2.h>
inline int inet_pton(int, const char*, void*){return 1;}
inline const char* inet_ntop(int, const void*, char*, size_t){return "";}
