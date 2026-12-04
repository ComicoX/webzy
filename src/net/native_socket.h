#pragma once
#include <cstddef>
#include <cstdint>
#include <climits>
#include <algorithm>
#include <string>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#endif
namespace net::native {
#ifdef _WIN32
using Socket=SOCKET;
using Length=int;
using Poll=WSAPOLLFD;
inline constexpr Socket invalid=INVALID_SOCKET;
inline bool ready(){struct Runtime{bool ok; Runtime(){WSADATA data{};ok=WSAStartup(MAKEWORD(2,2),&data)==0;}~Runtime(){if(ok)WSACleanup();}};static Runtime runtime;return runtime.ok;}
inline int error(){return WSAGetLastError();}
inline bool pending(int e){return e==WSAEWOULDBLOCK||e==WSAEINPROGRESS;}
inline bool retry(int e){return pending(e)||e==WSAEINTR;}
inline bool nonblocking(Socket s){u_long one=1;return ioctlsocket(s,FIONBIO,&one)==0;}
inline void close(Socket s){closesocket(s);}
inline void shutdown(Socket s){::shutdown(s,SD_BOTH);}
inline int poll(Poll* p,int ms){return WSAPoll(p,1,ms);}
inline int option(Socket s,int level,int opt,const int& v){return setsockopt(s,level,opt,reinterpret_cast<const char*>(&v),sizeof v);}
inline int get_error(Socket s,int& v){int n=sizeof v;return getsockopt(s,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&v),&n);}
inline long receive(Socket s,void* b,size_t n){return recv(s,static_cast<char*>(b),static_cast<int>(std::min(n,size_t(INT_MAX))),0);}
inline long send(Socket s,const void* b,size_t n){return ::send(s,static_cast<const char*>(b),static_cast<int>(std::min(n,size_t(INT_MAX))),0);}
inline long receive_from(Socket s,char* b,size_t n,sockaddr* a,Length* len){return recvfrom(s,b,static_cast<int>(n),0,a,len);}
inline std::string error_text(int e){return "Winsock error "+std::to_string(e);}
#else
using Socket=int;
using Length=socklen_t;
using Poll=pollfd;
inline constexpr Socket invalid=-1;
inline bool ready(){return true;}
inline int error(){return errno;}
inline bool pending(int e){return e==EINPROGRESS;}
inline bool retry(int e){return e==EAGAIN||e==EWOULDBLOCK||e==EINTR;}
inline bool nonblocking(Socket s){int flags=fcntl(s,F_GETFL,0);return flags>=0&&fcntl(s,F_SETFL,flags|O_NONBLOCK)==0;}
inline void close(Socket s){::close(s);}
inline void shutdown(Socket s){::shutdown(s,SHUT_RDWR);}
inline int poll(Poll* p,int ms){return ::poll(p,1,ms);}
inline int option(Socket s,int level,int opt,const int& v){return setsockopt(s,level,opt,&v,sizeof v);}
inline int get_error(Socket s,int& v){socklen_t n=sizeof v;return getsockopt(s,SOL_SOCKET,SO_ERROR,&v,&n);}
inline long receive(Socket s,void* b,size_t n){return recv(s,b,n,0);}
inline long send(Socket s,const void* b,size_t n){return ::send(s,b,n,MSG_NOSIGNAL);}
inline long receive_from(Socket s,char* b,size_t n,sockaddr* a,Length* len){return recvfrom(s,b,n,MSG_DONTWAIT,a,len);}
inline std::string error_text(int e){return std::strerror(e);}
#endif
}
