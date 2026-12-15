#ifndef AURA_CORE_HANDLE_H
#define AURA_CORE_HANDLE_H

#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <ostream>

#include "aura/aura.h"

namespace aura3d
{

/**
 * @brief A type-safe, opaque reference to an engine-owned resource.
 *
 * Each resource kind (texture, vertex buffer, audio clip, ...) instantiates
 * this with a distinct @p Tag, so the compiler rejects a TextureHandle passed
 * where a VertexBufferHandle is expected -- unlike a bare `u32`.
 *
 * The wrapped value has no meaning outside the subsystem that issued it.
 * Default-constructed to the invalid handle, so `Handle<Tag>{}` already means
 * "no resource"; see isValid() / isValidHandle().
 *
 * No arithmetic beyond ++ (for issuing handles from a pool counter). Code that
 * needs a raw storage index does so explicitly via value().
 *
 * Handles from a HandleTable (the renderer's resources) pack two numbers: slot(), where the resource is stored and the
 * index the GPU shaders see, and generation(), which changes each time the slot is freed. A handle kept after its
 * resource was destroyed then no longer matches, instead of naming whatever took the slot next:
 * https://floooh.github.io/2018/06/17/handles-vs-pointers.html
 *
 * @tparam Tag Unique, never-defined type distinguishing one resource family
 *             from another (e.g. `struct TextureTag;`). Used only as a
 *             template parameter, so it need not be complete.
 */
template <typename Tag> class Handle
{
  public:
    using ValueType = u32;

    //! Sentinel for "no resource". isValid() also rejects 0, matching every
    //! pool's 1-based indexing (index 0 reserved, never a valid handle).
    static constexpr ValueType kInvalidValue = std::numeric_limits<ValueType>::max();

    //! The low bits are the slot, the rest the generation: a million slots, 4096 generations before one repeats.
    static constexpr u32 kSlotBits = 20;
    static constexpr ValueType kSlotMask = (ValueType{1} << kSlotBits) - 1;
    //! The last slot is never issued, so that no handle equals kInvalidValue.
    static constexpr ValueType kMaxSlot = kSlotMask - 1;
    static constexpr ValueType kGenerations = ValueType{1} << (32 - kSlotBits);

    constexpr Handle() noexcept = default;

    /// The handle of @p slot (from 1) at @p generation (taken modulo kGenerations).
    [[nodiscard]] static constexpr Handle fromSlot(ValueType slot, ValueType generation = 0) noexcept
    {
        return Handle{(generation % kGenerations) << kSlotBits | (slot & kSlotMask)};
    }

    //! Explicit: constructing from a raw integer is always a deliberate act.
    constexpr explicit Handle(ValueType value) noexcept : _value(value)
    {
    }

    [[nodiscard]] constexpr ValueType value() const noexcept
    {
        return _value;
    }

    /// Where the resource is stored, from 1. Also the index the engine's shaders know it by, minus one.
    [[nodiscard]] constexpr ValueType slot() const noexcept
    {
        return _value & kSlotMask;
    }
    /// How many times the slot was freed before this handle was issued, modulo kGenerations.
    [[nodiscard]] constexpr ValueType generation() const noexcept
    {
        return _value >> kSlotBits;
    }

    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        //! Not slot() != 0: a counter-issued handle (audio clips) may pass a million. A table never issues slot 0.
        return _value != kInvalidValue && _value != 0;
    }

    friend constexpr bool operator==(const Handle &, const Handle &) noexcept = default;

    //! For issuing handles from a pool counter (`auto handle = _nextHandle++;`).
    //! No other arithmetic operator is exposed.
    constexpr Handle &operator++() noexcept
    {
        ++_value;
        return *this;
    }

    constexpr Handle operator++(int) noexcept
    {
        const Handle previous = *this;
        ++_value;
        return previous;
    }

    friend std::ostream &operator<<(std::ostream &os, const Handle &handle)
    {
        return os << handle._value;
    }

  private:
    ValueType _value = kInvalidValue;
};

/// True when @p handle refers to a resource rather than the sentinel.
template <typename Tag> [[nodiscard]] constexpr bool isValidHandle(Handle<Tag> handle) noexcept
{
    return handle.isValid();
}

} // namespace aura3d

template <typename Tag> struct std::hash<aura3d::Handle<Tag>>
{
    [[nodiscard]] size_t operator()(const aura3d::Handle<Tag> &handle) const noexcept
    {
        return std::hash<typename aura3d::Handle<Tag>::ValueType>{}(handle.value());
    }
};

#endif // AURA_CORE_HANDLE_H
