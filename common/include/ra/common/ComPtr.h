#pragma once

#include <cstddef>
#include <type_traits>
#include <utility>

#include <unknwn.h>

namespace ra::common {

// 轻量 COM 智能指针。用于替代 WRL ComPtr，使工程同时兼容 MSVC 与 MinGW。
template <typename T>
class ComPtr {
    static_assert(std::is_base_of_v<IUnknown, T> || std::is_same_v<T, IUnknown>,
                  "ComPtr<T> requires a COM interface type");

public:
    using InterfaceType = T;

    ComPtr() noexcept = default;
    ComPtr(std::nullptr_t) noexcept {}

    explicit ComPtr(T* pointer, bool addReference = false) noexcept : m_pointer(pointer) {
        if (m_pointer != nullptr && addReference) {
            m_pointer->AddRef();
        }
    }

    ComPtr(const ComPtr& other) noexcept : m_pointer(other.m_pointer) {
        if (m_pointer != nullptr) {
            m_pointer->AddRef();
        }
    }

    ComPtr(ComPtr&& other) noexcept : m_pointer(std::exchange(other.m_pointer, nullptr)) {}

    ~ComPtr() { Reset(); }

    ComPtr& operator=(const ComPtr& other) noexcept {
        if (this != &other) {
            ComPtr copy(other);
            Swap(copy);
        }
        return *this;
    }

    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            m_pointer = std::exchange(other.m_pointer, nullptr);
        }
        return *this;
    }

    ComPtr& operator=(std::nullptr_t) noexcept {
        Reset();
        return *this;
    }

    void Swap(ComPtr& other) noexcept { std::swap(m_pointer, other.m_pointer); }

    void Reset() noexcept {
        T* pointer = std::exchange(m_pointer, nullptr);
        if (pointer != nullptr) {
            pointer->Release();
        }
    }

    void Attach(T* pointer) noexcept {
        Reset();
        m_pointer = pointer;
    }

    [[nodiscard]] T* Detach() noexcept { return std::exchange(m_pointer, nullptr); }

    [[nodiscard]] T* Get() const noexcept { return m_pointer; }

    [[nodiscard]] T** GetAddressOf() noexcept { return &m_pointer; }

    [[nodiscard]] T* const* GetAddressOf() const noexcept { return &m_pointer; }

    [[nodiscard]] T** ReleaseAndGetAddressOf() noexcept {
        Reset();
        return &m_pointer;
    }

    T* operator->() const noexcept { return m_pointer; }

    [[nodiscard]] explicit operator bool() const noexcept { return m_pointer != nullptr; }

    [[nodiscard]] bool operator==(std::nullptr_t) const noexcept { return m_pointer == nullptr; }
    [[nodiscard]] bool operator!=(std::nullptr_t) const noexcept { return m_pointer != nullptr; }

    template <typename U>
    [[nodiscard]] HRESULT As(ComPtr<U>* output) const noexcept {
        if (output == nullptr) {
            return E_POINTER;
        }
        output->Reset();
        if (m_pointer == nullptr) {
            return E_POINTER;
        }
        return m_pointer->QueryInterface(
            __uuidof(U), reinterpret_cast<void**>(output->GetAddressOf()));
    }

private:
    T* m_pointer = nullptr;
};

}  // namespace ra::common
