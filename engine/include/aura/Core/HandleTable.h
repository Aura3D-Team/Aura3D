#ifndef AURA_CORE_HANDLE_TABLE_H
#define AURA_CORE_HANDLE_TABLE_H

#pragma once

#include <algorithm>
#include <deque>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

#include "aura/Core/Handle.h"
#include "aura/aura.h"

namespace aura3d
{

/**
 * @brief Objects by generational handle: the store behind every renderer resource.
 *
 * A handle's slot() says where its object is, and its generation() which object of that slot it is. remove() bumps the
 * slot's generation, so a handle kept after its object was destroyed stops matching instead of naming whatever takes
 * the slot next: https://floooh.github.io/2018/06/17/handles-vs-pointers.html
 *
 * A freed slot is not handed out again at once when @p reusableAt is given to remove(): the GPU may still be drawing
 * frames that index it, through the bindless texture table or the material array, and a slot rewritten under a pending
 * frame changes what that frame shows. reclaim(now) makes such slots available once @p now reaches their time.
 *
 * Two kinds of user:
 *  - The renderer front end issues handles: add(), or next() and then put() once the backend succeeded.
 *  - A backend mirrors it: put() at the handle it was given, and remove(). It never calls next() or add(), so the two
 *    sides agree on every slot without sharing a free list.
 *
 * @code
 * HandleTable<TextureHandle, Texture> textures;
 * const TextureHandle handle = textures.add(texture);
 * textures.remove(handle, frame + framesInFlight); // the slot waits for the GPU
 * textures.find(handle);                           // nullptr: the handle is stale
 * @endcode
 */
template <typename H, typename T> class HandleTable
{
    struct Slot
    {
        T value{}; //!< Meaningful while live; a default T otherwise, which holds nothing.
        typename H::ValueType generation = 0;
        bool live = false;
    };

  public:
    /// The handle the next add() returns, or an invalid one when every slot is in use.
    [[nodiscard]] H next() const noexcept
    {
        if (!_free.empty())
            return H::fromSlot(_free.back() + 1, _slots[_free.back()].generation);
        return _slots.size() < H::kMaxSlot ? H::fromSlot(static_cast<typename H::ValueType>(_slots.size()) + 1) : H{};
    }

    /// Stores @p value under next(); an invalid handle when the table is full.
    H add(T value)
    {
        const H handle = next();
        if (handle.isValid())
            put(handle, std::move(value));
        return handle;
    }

    /// Stores @p value under @p handle, whose slot must be free: the one next() gave, or the one the front end gave a
    /// backend.
    void put(H handle, T value)
    {
        //! Here rather than on the class: a nested type is not complete, so not default-constructible, while the class
        //! that holds the table is still being defined.
        static_assert(std::is_default_constructible_v<T>, "a freed slot holds a default T");
        const usize index = handle.slot() - 1;
        if (index >= _slots.size())
            _slots.resize(index + 1);
        if (!_free.empty() && _free.back() == index)
            _free.pop_back();
        else
            std::erase(_free, static_cast<typename H::ValueType>(index));
        _slots[index].value = std::move(value);
        _slots[index].generation = handle.generation();
        _slots[index].live = true;
    }

    /// Destroys @p handle's object and makes the handle stale. Its slot is free at once, or at reclaim(@p reusableAt).
    /// False when @p handle names nothing.
    bool remove(H handle, u64 reusableAt = 0)
    {
        Slot *slot = _slotOf(handle);
        if (!slot)
            return false;
        slot->value = T{};
        slot->live = false;
        slot->generation = (slot->generation + 1) % H::kGenerations;
        const auto index = static_cast<typename H::ValueType>(handle.slot() - 1);
        if (reusableAt == 0)
            _free.push_back(index);
        else
            _pending.emplace_back(reusableAt, index);
        return true;
    }

    /// Frees the slots remove() held back until @p now or earlier. Times only grow, so they come out in order.
    void reclaim(u64 now)
    {
        while (!_pending.empty() && _pending.front().first <= now)
        {
            _free.push_back(_pending.front().second);
            _pending.pop_front();
        }
    }

    [[nodiscard]] T *find(H handle) noexcept
    {
        Slot *slot = _slotOf(handle);
        return slot ? &slot->value : nullptr;
    }
    [[nodiscard]] const T *find(H handle) const noexcept
    {
        const Slot *slot = const_cast<HandleTable *>(this)->_slotOf(handle);
        return slot ? &slot->value : nullptr;
    }
    [[nodiscard]] bool contains(H handle) const noexcept
    {
        return find(handle) != nullptr;
    }
    /// For a handle known to name an object here.
    [[nodiscard]] T &operator[](H handle) noexcept
    {
        return _slots[handle.slot() - 1].value;
    }
    [[nodiscard]] const T &operator[](H handle) const noexcept
    {
        return _slots[handle.slot() - 1].value;
    }

    /// Over the objects that exist, in slot order.
    template <typename Slots, typename Value> class Iterator
    {
      public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = Value *;
        using reference = Value &;

        Iterator() = default;
        Iterator(Slots *slots, usize at) : _slots(slots), _at(at)
        {
            _skipEmpty();
        }
        [[nodiscard]] reference operator*() const
        {
            return (*_slots)[_at].value;
        }
        [[nodiscard]] pointer operator->() const
        {
            return &**this;
        }
        Iterator &operator++()
        {
            ++_at;
            _skipEmpty();
            return *this;
        }
        Iterator operator++(int)
        {
            Iterator previous = *this;
            ++*this;
            return previous;
        }
        [[nodiscard]] friend bool operator==(const Iterator &a, const Iterator &b) noexcept
        {
            return a._at == b._at;
        }

      private:
        void _skipEmpty()
        {
            while (_slots && _at < _slots->size() && !(*_slots)[_at].live)
                ++_at;
        }
        Slots *_slots = nullptr;
        usize _at = 0;
    };

    [[nodiscard]] auto begin() noexcept
    {
        return Iterator<std::vector<Slot>, T>{&_slots, 0};
    }
    [[nodiscard]] auto end() noexcept
    {
        return Iterator<std::vector<Slot>, T>{&_slots, _slots.size()};
    }
    [[nodiscard]] auto begin() const noexcept
    {
        return Iterator<const std::vector<Slot>, const T>{&_slots, 0};
    }
    [[nodiscard]] auto end() const noexcept
    {
        return Iterator<const std::vector<Slot>, const T>{&_slots, _slots.size()};
    }

    /// Calls @p visit(handle, object) for each object that exists, in slot order.
    template <typename Visit> void forEach(Visit &&visit)
    {
        for (usize index = 0; index < _slots.size(); ++index)
            if (_slots[index].live)
                visit(H::fromSlot(static_cast<typename H::ValueType>(index) + 1, _slots[index].generation),
                      _slots[index].value);
    }

    /// Objects that exist.
    [[nodiscard]] usize size() const noexcept
    {
        return static_cast<usize>(std::ranges::count_if(_slots,
                                                        [](const Slot &slot)
                                                        {
                                                            return slot.live;
                                                        }));
    }
    /// Destroys everything and starts over from slot 1 and generation 0.
    void clear() noexcept
    {
        _slots.clear();
        _free.clear();
        _pending.clear();
    }

  private:
    [[nodiscard]] Slot *_slotOf(H handle) noexcept
    {
        if (!handle.isValid() || handle.slot() > _slots.size())
            return nullptr;
        Slot &slot = _slots[handle.slot() - 1];
        return slot.live && slot.generation == handle.generation() ? &slot : nullptr;
    }

    std::vector<Slot> _slots;
    std::vector<typename H::ValueType> _free; //!< Slot indices put() may use, the most recently freed last.
    std::deque<std::pair<u64, typename H::ValueType>> _pending; //!< (reusable at, slot index), oldest first.
};

} // namespace aura3d

#endif // AURA_CORE_HANDLE_TABLE_H
