#pragma once

namespace MikuMikuPerch
{
    // What the generated motion layer is doing. Idle plays the VMD (plus procedural layers).
    // Sit, Lie and Hang rest on an edge at world y=0 (a window's top edge).
    // Bound: a hop off one foot like a triple jump's first step;
    // SideHop: a hop to the side off the far foot (direction: toward +x or -x of the model).
    // Air: in the air with no crouch first, the pose from the vertical speed (SetCarryMotion):
    // knees tucked going up and legs reaching down coming down.
    enum class Activity { Idle, Walk, Run, Jump, Sit, Lie, Hang, Grabbed, Fall, Bound, SideHop, Air };
    // The feeling on the face while talking (made of the model's standard face morphs).
    enum class Expression { Neutral, Smile, Surprise, Troubled, Angry, Sad, Shy };

    // A Jump starts with this long a crouch before the body leaves the ground.
    constexpr double JumpCrouchSeconds=0.22;
    // A Bound: its take-off, flight and landing.
    constexpr double BoundTakeoffSeconds=0.16,BoundAirSeconds=0.5,BoundLandSeconds=0.3;
    // A SideHop's take-off, flight and landing.
    constexpr double SideTakeoffSeconds=0.13,SideAirSeconds=0.34,SideLandSeconds=0.24;

}
