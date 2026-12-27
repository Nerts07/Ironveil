// What all our COM objects have in common.
//
// A COM object counts its users: AddRef adds one, Release removes one, and the last Release deletes the object.
// QueryInterface answers whether an object supports an interface, which has a fixed ID.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

#include "log.h"

namespace ironveil {

using Microsoft::WRL::ComPtr;

// Runs code that may throw and turns that into a result, because no exception may leave a COM function.
template <typename Function>
HRESULT Guard(Function function) {
    try {
        return function();
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

// `Main` is the newest interface of the object. `Others` are the older ones it is built on, for QueryInterface.
template <typename Main, typename... Others>
class ComObject : public Main {
public:
    ComObject() = default;
    ComObject(const ComObject&) = delete;
    ComObject& operator=(const ComObject&) = delete;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(Main) || ((riid == __uuidof(Others)) || ...)) {
            AddRef();
            *object = static_cast<Main*>(this);
            return S_OK;
        }
        Log(LogLevel::kInfo, "an object was asked for the unknown interface %08x-%04x-%04x-%02x%02x-...",
            static_cast<unsigned>(riid.Data1), riid.Data2, riid.Data3, riid.Data4[0], riid.Data4[1]);
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return references_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = references_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (!left) delete this;
        return left;
    }

protected:
    // Like AddRef, but fails when the last user has already let go and the object is being deleted.
    bool AddRefUnlessGone() {
        ULONG count = references_.load(std::memory_order_relaxed);
        while (count)
            if (references_.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) return true;
        return false;
    }
    virtual ~ComObject() = default;

private:
    std::atomic<ULONG> references_{1};  // whoever creates an object owns the first reference
};

// Gives a new object to the program, as the interface it asked for. Takes over the reference in `object`.
// Direct3D allows asking without a place for the result, to test whether a creation would work.
template <typename T>
HRESULT Hand(T* object, REFIID riid, void** result) {
    HRESULT hr = S_FALSE;
    if (result) hr = object->QueryInterface(riid, result);
    object->Release();
    return hr;
}

// Small pieces of data that a program attaches to an object, such as a name for debugging.
class PrivateData {
public:
    HRESULT Get(REFGUID name, UINT* size, void* data) const {
        if (!size) return E_INVALIDARG;
        const std::lock_guard lock(mutex_);
        const auto found = entries_.find(name);
        if (found == entries_.end()) {
            *size = 0;
            return DXGI_ERROR_NOT_FOUND;
        }
        const Entry& entry = found->second;
        const UINT needed = entry.object ? sizeof(IUnknown*) : static_cast<UINT>(entry.bytes.size());
        const UINT space = std::exchange(*size, needed);
        if (!data) return S_OK;
        if (space < needed) return DXGI_ERROR_MORE_DATA;
        if (entry.object) {
            IUnknown* object = entry.object.Get();
            object->AddRef();
            memcpy(data, &object, sizeof object);
        } else if (needed) {
            memcpy(data, entry.bytes.data(), needed);
        }
        return S_OK;
    }
    HRESULT Set(REFGUID name, UINT size, const void* data) {
        return Guard([&] {
            Entry entry;
            if (data) entry.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
            return Replace(name, std::move(entry), !data);
        });
    }
    HRESULT SetInterface(REFGUID name, const IUnknown* object) {
        return Guard([&] {
            Entry entry;
            entry.object = const_cast<IUnknown*>(object);
            return Replace(name, std::move(entry), !object);
        });
    }

private:
    struct Entry {
        std::vector<uint8_t> bytes;
        ComPtr<IUnknown> object;
    };
    struct Less {
        bool operator()(const GUID& a, const GUID& b) const { return memcmp(&a, &b, sizeof a) < 0; }
    };

    HRESULT Replace(REFGUID name, Entry entry, bool remove) {
        Entry old;  // destroyed after the lock, because releasing an object can run the program's code
        const std::lock_guard lock(mutex_);
        if (const auto found = entries_.find(name); found != entries_.end()) {
            old = std::move(found->second);
            entries_.erase(found);
        }
        if (!remove) entries_.emplace(name, std::move(entry));
        return S_OK;
    }

    mutable std::mutex mutex_;  // protects the entries: any thread may name an object
    std::map<GUID, Entry, Less> entries_;
};

}  // namespace ironveil
