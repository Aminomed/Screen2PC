#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace s2p {

bool ParseMacAddress(const std::wstring& macStr, uint8_t outMac[6]);
std::vector<uint8_t> BuildWolMagicPacket(const uint8_t mac[6]);
bool SendWakeOnLan(const uint8_t mac[6], const std::string& lastKnownIp = "");

} // namespace s2p
