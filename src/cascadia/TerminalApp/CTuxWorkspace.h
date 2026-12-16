#pragma once
#include <filesystem>
#include <fstream>
#include <json/json.h>
#include <string>
#include <vector>
#include <set>
#include <winrt/base.h>

namespace ClickTerminal::Workspace
{
    // Store a binary split tree as a preorder list. The first child's share
    // is the actual splitter ratio, not a row/column count approximation.
    inline bool Valid(const Json::Value& doc)
    {
        if (!doc.isObject() || doc["version"] != 1) return false;
        const auto& tabs = doc["tabs"];
        if (!tabs.isArray() || tabs.empty() || tabs.size() > 64) return false;
        unsigned leaves = 0;
        for (const auto& tab : tabs)
        {
            if (!tab.isObject() || !tab["nodes"].isArray()) return false;
            int pending = 1;
            for (const auto& node : tab["nodes"])
            {
                if (!pending || !node.isObject() || !node["split"].isUInt()) return false;
                const auto split = node["split"].asUInt();
                if (split == 0)
                {
                    if (++leaves > 128) return false;
                    --pending;
                    for (const auto* key : { "project", "nickname", "directory", "tool", "session" })
                        if (node.isMember(key) && !node[key].isString()) return false;
                }
                else
                {
                    if (split > 2 || !node["ratio"].isNumeric()) return false;
                    const auto ratio = node["ratio"].asFloat();
                    if (!(ratio > 0 && ratio < 1)) return false;
                    ++pending;
                }
            }
            if (pending || !tab["title"].isString()) return false;
        }
        return true;
    }

    // Never execute commands from a workspace file. Only known CLIs and
    // complete UUIDs are eligible, with no implicit "last session" fallback.
    inline std::wstring Resume(const std::wstring& tool, const std::string& id)
    {
        if (id.size() != 36) return {};
        for (size_t i = 0; i < id.size(); ++i)
        {
            if (i == 8 || i == 13 || i == 18 || i == 23)
            {
                if (id[i] != '-') return {};
            }
            else if (std::string_view{ "0123456789abcdefABCDEF" }.find(id[i]) == std::string_view::npos) return {};
        }
        if (tool != L"claude" && tool != L"codex" && tool != L"gemini") return {};
        return tool + (tool == L"codex" ? L" resume " : L" --resume ") + std::wstring{ id.begin(), id.end() } + L"\r";
    }

    inline bool Save(const std::filesystem::path& file, const Json::Value& doc)
    {
        if (!Valid(doc)) return false;
        auto temp = file;
        temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        std::ofstream stream{ temp, std::ios::binary | std::ios::trunc };
        stream << Json::writeString(Json::StreamWriterBuilder{}, doc);
        stream.close();
        if (stream && std::filesystem::file_size(temp) < 1024 * 1024 &&
            MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(temp.c_str());
        return false;
    }

    inline Json::Value Load(const std::filesystem::path& file)
    {
        std::error_code ec;
        if (std::filesystem::file_size(file, ec) >= 1024 * 1024 || ec) return {};
        std::ifstream stream{ file, std::ios::binary };
        Json::Value result;
        Json::CharReaderBuilder builder;
        builder["failIfExtra"] = true;
        builder["stackLimit"] = 32;
        if (!Json::parseFromStream(builder, stream, &result, nullptr) || !Valid(result)) return {};
        return result;
    }
}
