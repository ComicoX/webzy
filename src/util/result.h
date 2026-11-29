#pragma once
#include <optional>
#include <string>
#include <utility>

namespace util {

// Value-or-error for operations that can fail with a human-readable message.
// http_status is set when the failure came from an HTTP response (e.g. 401).
template <class T>
struct Result {
    std::optional<T> value;
    std::string error;
    int http_status = 0;

    static Result ok(T v) { Result r; r.value = std::move(v); return r; }
    static Result fail(std::string msg, int status = 0) { Result r; r.error = std::move(msg); r.http_status = status; return r; }
    explicit operator bool() const { return value.has_value(); }
    T& operator*() { return *value; }
    const T& operator*() const { return *value; }
    T* operator->() { return &*value; }
    const T* operator->() const { return &*value; }
    bool unauthorized() const { return http_status == 401 || http_status == 403; }
};

}  // namespace util
