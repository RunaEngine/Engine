#pragma once

// Small value-type wrapper over a yyjson mutable document whose root is a JSON object.
// Used for glTF "extras" and any engine data stored as JSON.
//
// Keys accept dotted paths: Set("runa.type", "Model") creates {"runa": {"type": "Model"}}.

#include <yyjson.h>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

class Json
{
private:
    yyjson_mut_doc* Doc = nullptr;

public:
    Json() = default;
    ~Json() { Reset(); }

    Json(const Json& other) { CopyFrom(other); }
    Json& operator=(const Json& other)
    {
        if (this != &other) { Reset(); CopyFrom(other); }
        return *this;
    }
    Json(Json&& other) noexcept : Doc(std::exchange(other.Doc, nullptr)) {}
    Json& operator=(Json&& other) noexcept
    {
        if (this != &other) { Reset(); Doc = std::exchange(other.Doc, nullptr); }
        return *this;
    }

    // Parses a JSON object. Returns std::nullopt if the text is not valid JSON or not an object.
    static std::optional<Json> Parse(std::string_view text)
    {
        yyjson_doc* doc = yyjson_read(text.data(), text.size(), 0);
        if (!doc) return std::nullopt;

        Json result;
        if (yyjson_is_obj(yyjson_doc_get_root(doc)))
            result.Doc = yyjson_doc_mut_copy(doc, nullptr);
        yyjson_doc_free(doc);

        if (!result.Doc) return std::nullopt;
        return result;
    }

    // Deep copy of an object value from another document (e.g. a glTF writer document).
    static Json FromValue(yyjson_val* value)
    {
        Json result;
        if (!yyjson_is_obj(value)) return result;
        result.Doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_doc_set_root(result.Doc, yyjson_val_mut_copy(result.Doc, value));
        return result;
    }

    // Copy of the object at path (empty Json if missing or not an object).
    Json GetObject(std::string_view path) const
    {
        Json result;
        yyjson_mut_val* val = Find(path);
        if (!yyjson_mut_is_obj(val)) return result;
        result.Doc = yyjson_mut_doc_new(nullptr);
        yyjson_mut_doc_set_root(result.Doc, yyjson_mut_val_mut_copy(result.Doc, val));
        return result;
    }

    // Removes the object at path if it exists and has no members. Returns true if removed.
    bool RemoveIfEmpty(std::string_view path)
    {
        yyjson_mut_val* val = Find(path);
        if (!yyjson_mut_is_obj(val) || yyjson_mut_obj_size(val) != 0) return false;
        return Remove(path);
    }

    std::string Dump(bool pretty = false) const
    {
        if (!Doc) return "{}";
        size_t len = 0;
        char* text = yyjson_mut_write(Doc, pretty ? YYJSON_WRITE_PRETTY_TWO_SPACES : 0, &len);
        if (!text) return "{}";
        std::string out(text, len);
        free(text);
        return out;
    }

    bool IsEmpty() const
    {
        return !Doc || yyjson_mut_obj_size(yyjson_mut_doc_get_root(Doc)) == 0;
    }

    bool Has(std::string_view path) const { return Find(path) != nullptr; }

    template <typename T>
    std::optional<T> Get(std::string_view path) const
    {
        yyjson_mut_val* val = Find(path);
        if (!val) return std::nullopt;

        if constexpr (std::is_same_v<T, bool>)
        {
            if (yyjson_mut_is_bool(val)) return yyjson_mut_get_bool(val);
        }
        else if constexpr (std::is_integral_v<T>)
        {
            if (yyjson_mut_is_int(val)) return (T)yyjson_mut_get_sint(val);
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
            if (yyjson_mut_is_num(val)) return (T)yyjson_mut_get_num(val);
        }
        else if constexpr (std::is_same_v<T, std::string>)
        {
            if (yyjson_mut_is_str(val)) return std::string(yyjson_mut_get_str(val), yyjson_mut_get_len(val));
        }
        else
        {
            static_assert(sizeof(T) == 0, "Json::Get: unsupported type");
        }
        return std::nullopt;
    }

    template <typename T>
    T Get(std::string_view path, T defaultValue) const
    {
        return Get<T>(path).value_or(std::move(defaultValue));
    }

    void Set(std::string_view path, bool value) { SetValue(path, yyjson_mut_bool(EnsureDoc(), value)); }
    void Set(std::string_view path, int value) { SetValue(path, yyjson_mut_sint(EnsureDoc(), value)); }
    void Set(std::string_view path, int64_t value) { SetValue(path, yyjson_mut_sint(EnsureDoc(), value)); }
    void Set(std::string_view path, double value) { SetValue(path, yyjson_mut_real(EnsureDoc(), value)); }
    void Set(std::string_view path, std::string_view value)
    {
        SetValue(path, yyjson_mut_strncpy(EnsureDoc(), value.data(), value.size()));
    }
    void Set(std::string_view path, const char* value) { Set(path, std::string_view(value)); }
    void Set(std::string_view path, const Json& value)
    {
        yyjson_mut_doc* doc = EnsureDoc();
        SetValue(path, value.Doc ? yyjson_mut_val_mut_copy(doc, yyjson_mut_doc_get_root(value.Doc)) : yyjson_mut_obj(doc));
    }

    bool Remove(std::string_view path)
    {
        auto [parent, key] = SplitParent(path, false);
        if (!parent) return false;
        return yyjson_mut_obj_remove_keyn(parent, key.data(), key.size()) != nullptr;
    }

    // Root object, for code that needs the full yyjson API (e.g. serializers). May be null when empty.
    yyjson_mut_val* Root() const { return Doc ? yyjson_mut_doc_get_root(Doc) : nullptr; }

private:
    void Reset()
    {
        if (Doc) yyjson_mut_doc_free(Doc);
        Doc = nullptr;
    }

    void CopyFrom(const Json& other)
    {
        if (other.Doc) Doc = yyjson_mut_doc_mut_copy(other.Doc, nullptr);
    }

    yyjson_mut_doc* EnsureDoc()
    {
        if (!Doc)
        {
            Doc = yyjson_mut_doc_new(nullptr);
            yyjson_mut_doc_set_root(Doc, yyjson_mut_obj(Doc));
        }
        return Doc;
    }

    yyjson_mut_val* Find(std::string_view path) const
    {
        yyjson_mut_val* cur = Root();
        while (cur && !path.empty())
        {
            size_t dot = path.find('.');
            std::string_view key = path.substr(0, dot);
            if (!yyjson_mut_is_obj(cur)) return nullptr;
            cur = yyjson_mut_obj_getn(cur, key.data(), key.size());
            path = (dot == std::string_view::npos) ? std::string_view() : path.substr(dot + 1);
        }
        return cur;
    }

    // Returns the object that holds the last key of the path, creating intermediate objects if requested.
    std::pair<yyjson_mut_val*, std::string_view> SplitParent(std::string_view path, bool create)
    {
        if (create) EnsureDoc();
        yyjson_mut_val* cur = Root();
        if (!cur) return { nullptr, {} };

        size_t dot;
        while ((dot = path.find('.')) != std::string_view::npos)
        {
            std::string_view key = path.substr(0, dot);
            yyjson_mut_val* next = yyjson_mut_obj_getn(cur, key.data(), key.size());
            if (!next || !yyjson_mut_is_obj(next))
            {
                if (!create) return { nullptr, {} };
                yyjson_mut_obj_remove_keyn(cur, key.data(), key.size());
                next = yyjson_mut_obj(Doc);
                yyjson_mut_obj_add(cur, yyjson_mut_strncpy(Doc, key.data(), key.size()), next);
            }
            cur = next;
            path = path.substr(dot + 1);
        }
        return { cur, path };
    }

    void SetValue(std::string_view path, yyjson_mut_val* value)
    {
        auto [parent, key] = SplitParent(path, true);
        yyjson_mut_obj_remove_keyn(parent, key.data(), key.size());
        yyjson_mut_obj_add(parent, yyjson_mut_strncpy(Doc, key.data(), key.size()), value);
    }
};
