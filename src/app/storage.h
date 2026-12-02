// Tiny key->text persistence (auth state, settings). Files on desktop; the TV path is decided
// when that platform layer exists.
#pragma once
#include <cstddef>
#include <map>
#include <optional>
#include <string>

namespace app {

class Storage {
public:
    virtual ~Storage() = default;
    virtual std::optional<std::string> read(const std::string& name) = 0;
    virtual bool write(const std::string& name, const std::string& data) = 0;
    virtual void remove(const std::string& name) = 0;
    virtual bool reset_app_data() = 0;
    virtual std::optional<std::string> take(const std::string& name, size_t limit) {
        auto result=read(name);if(result){remove(name);if(result->size()>limit)result->clear();}return result;
    }
};

class MemoryStorage final : public Storage {
public:
    std::optional<std::string> read(const std::string& n) override { auto i = m_.find(n); return i == m_.end() ? std::nullopt : std::optional<std::string>(i->second); }
    bool write(const std::string& n, const std::string& d) override { m_[n] = d; return true; }
    void remove(const std::string& n) override { m_.erase(n); }
    bool reset_app_data() override { m_.clear(); return true; }
private:
    std::map<std::string, std::string> m_;
};

// Files under `dir`, created owner-only (0700 dir, 0600 files): they hold the account token.
class FileStorage final : public Storage {
public:
    explicit FileStorage(std::string dir) : dir_(std::move(dir)) {}
    std::optional<std::string> read(const std::string& name) override;
    bool write(const std::string& name, const std::string& data) override;
    void remove(const std::string& name) override;
    bool reset_app_data() override;
    std::optional<std::string> take(const std::string& name, size_t limit) override;
    static std::string default_dir();  // $XDG_CONFIG_HOME/webzy or ~/.config/webzy
private:
    std::string dir_;
};

}  // namespace app
