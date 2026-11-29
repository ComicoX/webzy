// Scripted HTTP client for tests: later rules override earlier ones; every request is logged.
#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "net/http.h"

struct FakeHttp : net::IHttpClient {
    struct Rule { std::string method, contains; net::HttpResponse resp; };
    std::vector<Rule> rules;
    std::vector<net::HttpRequest> log;
    std::mutex m;

    void on(const std::string& method, const std::string& contains, int status, const std::string& body) {
        rules.push_back({method, contains, {status, body, {}}});
    }
    void fail(const std::string& contains, const std::string& err = "connection refused") {
        rules.push_back({"", contains, {0, {}, err}});
    }
    net::HttpResponse send(const net::HttpRequest& req) override {
        std::lock_guard<std::mutex> l(m);
        log.push_back(req);
        for (size_t i = rules.size(); i-- > 0;)
            if ((rules[i].method.empty() || rules[i].method == req.method) && req.url.find(rules[i].contains) != std::string::npos)
                return rules[i].resp;
        return {404, "not found", {}};
    }
    int count(const std::string& contains) {
        std::lock_guard<std::mutex> l(m);
        int n = 0;
        for (auto& r : log) n += r.url.find(contains) != std::string::npos;
        return n;
    }
    static std::string header(const net::HttpRequest& r, const std::string& k) {
        for (auto& [a, b] : r.headers) if (a == k) return b;
        return {};
    }
};
