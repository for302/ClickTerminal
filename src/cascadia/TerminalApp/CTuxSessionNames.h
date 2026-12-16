#pragma once
#include <filesystem>
#include <chrono>
#include <vector>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <json/json.h>
#include <winrt/base.h>

namespace ClickTerminal::SessionNames
{
    namespace fs = std::filesystem;
    inline fs::path Home(const wchar_t* key, const wchar_t* fallback)
    {
        wchar_t path[4096]{};
        auto size = GetEnvironmentVariableW(key, path, 4096);
        if (size && size < 4096) return path;
        size = GetEnvironmentVariableW(L"USERPROFILE", path, 4096);
        if (!size || size >= 4096) throw std::runtime_error("profile");
        return fs::path{ path } / fallback;
    }

    inline Json::Value Parse(std::string_view line)
    {
        Json::Value value;
        std::unique_ptr<Json::CharReader> reader{ Json::CharReaderBuilder{}.newCharReader() };
        if (line.size() > 65536 || !reader->parse(line.data(), line.data() + line.size(), &value, nullptr) || !value.isObject()) return {};
        return value;
    }

    inline std::wstring Clean(const Json::Value& value)
    {
        if (!value.isString()) return {};
        std::wstring name{ winrt::to_hstring(value.asString()) };
        for (auto& c : name) if (c < 32) c = L' ';
        if (name.size() > 256) name.resize(256);
        if (!name.empty() && name.back() >= 0xd800 && name.back() <= 0xdbff) name.pop_back();
        return name.find_first_not_of(L' ') == name.npos ? L"" : name;
    }

    inline std::wstring Codex(const std::string& id)
    {
        const auto path = Home(L"CODEX_HOME", L".codex") / "session_index.jsonl";
        static std::mutex lock;
        static fs::path previous;
        static fs::file_time_type stamp;
        static std::unordered_map<std::string, std::wstring> names;
        std::scoped_lock guard{ lock };
        const auto updated = fs::last_write_time(path);
        if (previous != path || stamp != updated)
        {
            std::ifstream file{ path };
            if (!file) return {};
            decltype(names) next;
            for (std::string line; std::getline(file, line); )
            {
                const auto row = Parse(line);
                if (row["id"].isString() && row["thread_name"].isString())
                    next[row["id"].asString()] = Clean(row["thread_name"]);
            }
            if (file.bad()) return {};
            names.swap(next);
            stamp = updated;
            previous = path;
        }
        const auto it = names.find(id);
        return it == names.end() ? L"" : it->second;
    }

    inline std::wstring GeminiFile(const fs::path& path, const std::string& id)
    {
        std::ifstream file{ path, std::ios::binary };
        if (!file) return {};
        const auto size = fs::file_size(path);
        auto read = [&](size_t length) {
            std::string chunk(length, '\0');
            file.read(chunk.data(), static_cast<std::streamsize>(length));
            chunk.resize(static_cast<size_t>(file.gcount()));
            return chunk;
        };
        auto data = read(65536);
        const auto head = Parse(std::string_view{ data }.substr(0, data.find('\n')));
        if (!head["sessionId"].isString()) return {};
        auto current = head["sessionId"].asString();
        auto name = Clean(head["summary"]);
        auto title = Clean(head["title"]);
        if (size > data.size())
        {
            file.seekg(static_cast<std::streamoff>(size - 65536));
            data = read(65536);
        }
        std::istringstream lines{ data };
        for (std::string line; std::getline(lines, line); )
        {
            if (line.find("\"$set\"") == line.npos) continue;
            const auto row = Parse(line);
            const auto& update = row["$set"];
            if (!update.isObject()) continue;
            if (update["sessionId"].isString()) current = update["sessionId"].asString();
            if (update.isMember("summary")) name = Clean(update["summary"]);
            if (update.isMember("title")) title = Clean(update["title"]);
        }
        if (current != id) return {};
        return title.empty() ? name : title;
    }

    inline std::wstring Gemini(const std::string& id)
    {
        if (id.size() < 8 || id.find_first_not_of("abcdefABCDEF0123456789-") != id.npos) return {};
        const auto base = Home(L"GEMINI_CLI_HOME", L"") / ".gemini" / "tmp";
        static std::mutex lock;
        static std::unordered_map<std::string, std::pair<fs::path, uint64_t>> cache;
        std::scoped_lock guard{ lock };
        auto& [path, checked] = cache[id];
        if (!path.empty() && fs::exists(path)) return GeminiFile(path, id);
        if (checked && GetTickCount64() - checked < 30000) return {};
        checked = GetTickCount64();
        // A resumed chat may keep the previous file name. Check only a few
        // recently modified candidates after looking for the exact filename.
        std::vector<fs::path> recent;
        for (const auto& project : fs::directory_iterator(base))
        {
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(project.path() / "chats", ec))
            {
                const auto stem = entry.path().stem().string();
                if (entry.path().extension() != ".jsonl" && entry.path().extension() != ".json") continue;
                if (!stem.ends_with(id.substr(0, 8)) && stem != id)
                {
                    if (recent.size() < 10 && entry.last_write_time(ec) > fs::file_time_type::clock::now() - std::chrono::minutes(5))
                        recent.push_back(entry.path());
                    continue;
                }
                auto name = GeminiFile(entry.path(), id);
                if (!name.empty()) { path = entry.path(); return name; }
            }
        }
        for (const auto& candidate : recent)
        {
            auto name = GeminiFile(candidate, id);
            if (!name.empty()) { path = candidate; return name; }
        }
        return {};
    }

    inline std::wstring Lookup(const std::wstring& tool, const std::string& id, DWORD pid, uint64_t start) noexcept
    {
        try
        {
            if (tool == L"codex" && !id.empty()) return Codex(id);
            if (tool == L"gemini" && !id.empty()) return Gemini(id);
            if (tool == L"claude" && pid)
            {
                const auto path = Home(L"CLAUDE_CONFIG_DIR", L".claude") / "sessions" / (std::to_wstring(pid) + L".json");
                if (fs::file_size(path) > 65536) return {};
                std::ifstream file{ path };
                const auto row = Parse(std::string{ std::istreambuf_iterator<char>{ file }, {} });
                if (!row["pid"].isUInt() || row["pid"].asUInt() != pid) return {};
                if (!id.empty() && row["sessionId"] != id) return {};
                if (id.empty() && (!start || row["procStart"].asString() != std::to_string(start))) return {};
                return Clean(row["name"]);
            }
        }
        catch (...) {}
        return {};
    }
}
