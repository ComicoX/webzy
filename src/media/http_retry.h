// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <curl/curl.h>
#include <chrono>
#include <thread>
namespace media {
inline constexpr int http_attempts=3;
inline bool transient_http_failure(CURLcode rc,long status){
    // Never retry authentication, permissions, malformed payloads, TLS or redirects.
    if(rc==CURLE_OK)return status==408||status==429||status==500||status==502||status==503||status==504;
    if(status>=400&&status!=408&&status!=429&&status!=500&&status!=502&&status!=503&&status!=504)return false;
    return rc==CURLE_COULDNT_RESOLVE_HOST||rc==CURLE_COULDNT_CONNECT||rc==CURLE_OPERATION_TIMEDOUT||rc==CURLE_SEND_ERROR||rc==CURLE_RECV_ERROR||rc==CURLE_GOT_NOTHING||rc==CURLE_PARTIAL_FILE||rc==CURLE_HTTP2||rc==CURLE_HTTP2_STREAM;
}
template<class Cancel> bool retry_wait(int attempt,const Cancel& cancel){
    for(int elapsed=0;elapsed<500*(attempt+1);elapsed+=50){if(cancel())return false;std::this_thread::sleep_for(std::chrono::milliseconds(50));}
    return !cancel();
}
}
