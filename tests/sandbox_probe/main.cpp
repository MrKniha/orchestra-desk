// Test helper run inside the sandbox. Plain C++ so it has no dependencies to make visible in the sandbox.
// Exit codes: 0 ok, 2 usage, 3 the operation failed.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // keep windows.h from pulling in the old winsock.h
#endif
#include <windows.h>
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

std::string self;

bool connectLocal(int port) {
#ifdef _WIN32
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return false;
#else
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0) return false;
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<unsigned short>(port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifdef _WIN32
  // An app container drops loopback SYNs, and a blocking connect would wait ~20 s: give up after 3 s.
  u_long nonBlocking = 1;
  ioctlsocket(s, FIONBIO, &nonBlocking);
  bool ok = connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
  if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
    fd_set writable;
    fd_set failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    timeval tv{3, 0};
    ok = select(0, nullptr, &writable, &failed, &tv) > 0 && FD_ISSET(s, &writable);
  }
#else
  const bool ok = connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
#endif
#ifdef _WIN32
  closesocket(s);
#else
  close(s);
#endif
  return ok;
}

// Starts `self args` without waiting. Returns false when the OS refuses.
bool spawn(const std::string& args) {
#ifdef _WIN32
  std::string cmd = "\"" + self + "\" " + args;
  STARTUPINFOA si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
#else
  const pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    execl("/bin/sh", "sh", "-c", ("exec '" + self + "' " + args).c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  return true;
#endif
}

void sleepMs(long ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

}  // namespace

int main(int argc, char** argv) {
  self = argv[0];
  if (argc < 2) return 2;
  const std::string cmd = argv[1];
  if (cmd == "echo" && argc >= 3) {
    std::cout << argv[2] << std::endl;
    return 0;
  }
  if (cmd == "write" && argc >= 4) {
    std::ofstream f(argv[2], std::ios::binary);
    f << argv[3];
    f.close();
    return f ? 0 : 3;
  }
  if (cmd == "read" && argc >= 3) {
    std::ifstream f(argv[2], std::ios::binary);
    if (!f) return 3;
    std::cout << f.rdbuf();
    return 0;
  }
  if (cmd == "env" && argc >= 3) {
    const char* v = std::getenv(argv[2]);
    std::cout << (v ? v : "") << std::endl;
    return 0;
  }
  if (cmd == "connect" && argc >= 3) {
    return connectLocal(std::atoi(argv[2])) ? 0 : 3;
  }
  if (cmd == "sleep" && argc >= 3) {
    sleepMs(std::atol(argv[2]));
    return 0;
  }
  if (cmd == "spawn" && argc >= 3) {  // fork-bomb style: how many children can we start?
    const int n = std::atoi(argv[2]);
    int started = 0;
    for (int i = 0; i < n && spawn("sleep 5000"); ++i) ++started;
    std::cout << started << std::endl;
    return 0;
  }
  if (cmd == "mark-later" && argc >= 4) {
    sleepMs(std::atol(argv[3]));
    std::ofstream(argv[2]) << "alive";
    return 0;
  }
  if (cmd == "spawn-orphan" && argc >= 3) {  // a child that outlives us unless the whole tree is killed
    if (!spawn(std::string("mark-later \"") + argv[2] + "\" 1500")) return 3;
    sleepMs(60000);
    return 0;
  }
  return 2;
}
