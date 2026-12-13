// HandleTable and the generational handles it issues: what every renderer resource is stored in.
#include <vector>

#include "aura/Core/HandleTable.h"
#include "aura/Renderer/RenderHandles.h"

#include "TestUtils.h"

using namespace aura3d;

namespace
{

void handlesPackSlotAndGeneration()
{
    const TextureHandle handle = TextureHandle::fromSlot(5, 3);
    AURA_CHECK(handle.slot() == 5 && handle.generation() == 3, "a handle keeps its slot and generation apart");
    AURA_CHECK(handle.isValid(), "and is valid");
    AURA_CHECK(TextureHandle::fromSlot(5).value() == 5, "generation 0 is the plain slot number, as before 1.0");
    AURA_CHECK(TextureHandle::fromSlot(5, TextureHandle::kGenerations).generation() == 0,
               "generations wrap instead of spilling into another field");
    AURA_CHECK(!TextureHandle{}.isValid() && !TextureHandle{0}.isValid(), "the sentinel and 0 name nothing");
}

void removedHandlesGoStale()
{
    HandleTable<TextureHandle, int> table;
    const TextureHandle first = table.add(10);
    const TextureHandle second = table.add(20);
    AURA_CHECK(first.slot() == 1 && second.slot() == 2, "slots count from 1 in creation order");
    AURA_CHECK(table.find(first) && *table.find(first) == 10, "a handle finds its object");

    AURA_CHECK(table.remove(first), "an object is removed");
    AURA_CHECK(!table.remove(first), "only once");
    AURA_CHECK(!table.find(first), "and its handle finds nothing after");

    const TextureHandle reused = table.add(30);
    AURA_CHECK(reused.slot() == first.slot() && reused != first, "the slot is reused under a new generation");
    AURA_CHECK(!table.find(first) && *table.find(reused) == 30, "so the old handle does not name the new object");
    AURA_CHECK(table.size() == 2, "two objects exist");
}

void slotsWaitForTheirTime()
{
    //! A slot the GPU indexes is reusable only once the frames that may read it are done.
    HandleTable<TextureHandle, int> table;
    const TextureHandle handle = table.add(1);
    table.remove(handle, 5);
    AURA_CHECK(table.next().slot() == 2, "a slot freed for time 5 is not given out before it");
    table.reclaim(4);
    AURA_CHECK(table.next().slot() == 2, "nor at time 4");
    table.reclaim(5);
    AURA_CHECK(table.next().slot() == 1, "at time 5 it is");
}

void backendsMirrorTheFrontEnd()
{
    //! The front end issues handles; a backend puts its object at the same one and never picks a slot itself.
    HandleTable<TextureHandle, int> front;
    HandleTable<TextureHandle, int> back;
    const TextureHandle first = front.add(1);
    back.put(first, 100);
    front.remove(first);
    back.remove(first);
    const TextureHandle second = front.add(2);
    back.put(second, 200);
    AURA_CHECK(second.slot() == first.slot(), "the front end reuses the slot");
    AURA_CHECK(back.find(second) && *back.find(second) == 200 && !back.find(first),
               "and the backend holds the new object there, under the new generation only");
}

void iterationSkipsHoles()
{
    HandleTable<TextureHandle, int> table;
    const TextureHandle a = table.add(1);
    table.add(2);
    table.add(3);
    table.remove(a);
    int sum = 0;
    for (const int value : table)
        sum += value;
    AURA_CHECK(sum == 5, "iteration visits only objects that exist");
    std::vector<TextureHandle> seen;
    table.forEach(
        [&](TextureHandle handle, int)
        {
            seen.push_back(handle);
        });
    AURA_CHECK(seen.size() == 2 && table.find(seen[0]) && table.find(seen[1]),
               "forEach gives each a handle that finds it");
    table.clear();
    AURA_CHECK(table.size() == 0 && table.next().slot() == 1, "clear() starts over");
}

} // namespace

int main()
{
    handlesPackSlotAndGeneration();
    removedHandlesGoStale();
    slotsWaitForTheirTime();
    backendsMirrorTheFrontEnd();
    iterationSkipsHoles();
    return aura3d::test::failureCount() == 0 ? 0 : 1;
}
