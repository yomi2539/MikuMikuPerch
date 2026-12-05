# Local VMD Bounds Implementation Plan

> **For agentic workers:** Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Keep shot-class local VMD playback inside the desktop window by widening the frame to the current horizontal bounds.

**Architecture:** `DesktopPet::updateClipFrame()` already widens for built-in gesture reach. Extend it to ratchet the width to the current `Character::Bounds()` X extent while any `PetMotion` shot is playing, then restore the normal width when the shot ends. `PetMotion::blocksAutomaticTravel()` also covers click shots so a traveling click VMD is not interrupted by auto-walk.

**Tech Stack:** C++20, Qt 6, CMake, CTest.

**Spec:** `docs/superpowers/specs/2026-12-05-local-vmd-bounds-design.md`

## Global Constraints

- Do not commit or push; leave a reviewable working tree.
- Preserve the existing Qt/plugin SDK architecture; do not reintroduce Win32 code.
- Cover only shot-class local VMDs (`PetMotion::playing()`); Walk/Run/Window/Face keep their current specialized behavior.
- Keep horizontal travel visible: widen symmetrically around the existing screen center, do not recenter `camera.pan`.

## Review Focus

- Non-`Character` avatars: `dynamic_cast` fails and the code must fall back to `clipReach()` only.
- Huge or invalid bounds: width must stay capped by `max(normal, area.width())`.
- Shot fade-out: the widened width must be kept until `playing()` becomes false, then restored.
- Perched/window travel: after resizing, `alignOnWindow()` must run when `surfaceId` is not empty.
- Wayland without native placement: width may resize but `canPosition == false` must not move the widget.

---

### Task 1: Add failing local-VMD regression coverage

**Files:**
- Modify: `tests/qt/IdleTests.cpp`

**Interfaces:**
- Consumes: existing `original_idle_clip` scenario, `PetMotion::playVmd`, `PetMotion::stop`, `waitUntil`.
- Produces: `original_idle_clip` coverage for both built-in `clip:MOONWALK` and local `playVmd(moonwalk.vmd)`.

- [ ] **Step 1: Extend the `clip` scenario**

Replace the current `if(mode=="clip")` block with:

```cpp
if(mode=="clip") {
    wait(100);
    const int normal=pet.width();
    require(pet.motionController().preview("clip:MOONWALK"),"built-in moonwalk preview did not start");
    waitUntil([&]{return pet.width()>normal;});
    pet.motionController().stop();
    waitUntil([&]{return pet.width()==normal;});
    QString error;
    require(pet.motionController().playVmd(QDir(argv[4]).filePath("moonwalk.vmd"),error),"local moonwalk VMD did not start");
    waitUntil([&]{return pet.width()>normal;});
    pet.motionController().stop();
    waitUntil([&]{return pet.width()==normal;});
    return 0;
}
```

- [ ] **Step 2: Build and observe the failure**

Run: `cmake --build build --target original_idle_test -j2 && cd build && ctest --output-on-failure -R '^original_idle_clip$'`
Expected: FAIL with `test condition timed out` after the local `playVmd` wait, because only built-in gesture reach currently widens the frame.

### Task 2: Implement dynamic shot bounds

**Files:**
- Modify: `src/qt/DesktopPet.cpp`
- Modify: `src/qt/DesktopPet.hpp`
- Modify: `src/qt/PetMotion.cpp`

**Interfaces:**
- Consumes: `PetMotion::playing() const`, `PetMotion::clipReach() const`, `mmp::Character::Bounds() const -> CharacterBounds{lo,hi}`, `DesktopPet::pixelsPerModelUnit() const -> double`, `DesktopPet::workArea()`, `DesktopPet::alignOnWindow()`.
- Produces: private `DesktopPet::motionFrameWidth` ratchet used only by `updateClipFrame()`.

- [ ] **Step 1: Add the ratchet member and include**

In `src/qt/DesktopPet.hpp`, add `int motionFrameWidth = 0;` near `frameInterval`. In `src/qt/DesktopPet.cpp`, add `#include "../avatar/Character.hpp"`.

- [ ] **Step 2: Replace `updateClipFrame()`**

Use this logic (member names exact):

```cpp
void DesktopPet::updateClipFrame()
{
    const float reach = gestures.clipReach();
    const bool framing = reach > 0 || gestures.playing();
    const int normal = std::max(1, height() * 4 / 5);
    const QRect area = workArea();
    const int limit = std::max(normal, area.width());
    int needed = normal;
    if (reach > 0)
        needed = std::max(needed, std::min(limit, normal + qRound(2 * reach * pixelsPerModelUnit())));
    if (framing)
        if (auto *native = dynamic_cast<mmp::Character *>(character.get()))
        {
            const auto bounds = native->Bounds();
            const float margin = .07f * std::max(1.f, bounds.hi.y - bounds.lo.y);
            const double half = (std::max(std::abs(bounds.lo.x), std::abs(bounds.hi.x)) + margin) *
                                pixelsPerModelUnit();
            needed = std::max(needed, std::min(limit, qRound(2 * half)));
        }
    if (framing)
        motionFrameWidth = std::max(motionFrameWidth, needed);
    else
        motionFrameWidth = 0;
    int desired = framing ? motionFrameWidth : normal;
    desired = std::max(1, desired);
    if (desired == width())
        return;
    const QPoint soles(x() + width() / 2, y() + height());
    resize(desired, height());
    if (canPosition)
    {
        move(soles.x() - width() / 2, soles.y() - height());
        travel = pos();
        if (!surfaceId.isEmpty())
            alignOnWindow();
    }
}
```

- [ ] **Step 3: Block auto travel for click shots**

In `PetMotion::blocksAutomaticTravel()`, include `Impl::Shot::Click` with the existing `Occasional`/`Preview` shot check so a traveling click VMD is not interrupted.

- [ ] **Step 4: Build and run focused tests**

Run: `cmake --build build --target original_idle_test original_motion_test -j2 && cd build && ctest --output-on-failure -R 'original_idle_clip|original_motions|original_idle_sleep_walk|original_idle_travel|original_idle_sit'`
Expected: all listed tests PASS.
