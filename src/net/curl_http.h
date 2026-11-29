// libcurl-backed IHttpClient (desktop). Each request uses its own easy handle, so send() is
// safe from multiple worker threads. TLS verification stays on.
#pragma once
#include "net/http.h"

namespace net {

class CurlHttp final : public IHttpClient {
public:
    CurlHttp();
    ~CurlHttp() override;
    HttpResponse send(const HttpRequest& req) override;
};

}  // namespace net
