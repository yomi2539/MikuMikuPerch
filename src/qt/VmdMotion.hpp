// SPDX-License-Identifier: MIT
#pragma once
#include <mmp/runtime3d/RigBridge.hpp>
#include <QString>

namespace mmp::qtapp
{
// The bone and facial tracks of an MMD VMD 0002. Coordinates are MMD model units.
class VmdMotion
{
    struct BoneFrame
    {
        uint32_t frame;
        RigBoneKey key;
        std::array<unsigned char, 16> curves;
    };
    struct MorphFrame
    {
        uint32_t frame;
        float weight;
    };
    struct IKFrame { uint32_t frame; bool enabled; };

  public:
    // Track pointers refer to the immutable clip. Rebind after changing character skeletons.
    struct Binding
    {
        struct Bone
        {
            int index;
            const std::vector<BoneFrame> *track;
            Quat pre{}, post{};
            const std::vector<IKFrame> *ikTrack = nullptr;
            bool bakedLeg = false;
        };
        struct Morph
        {
            int index;
            const std::vector<MorphFrame> *track;
        };
        std::vector<Bone> bones;
        std::vector<Morph> morphs;
    };

    explicit VmdMotion(const QString &path);
    Binding bind(const RigDescription &) const;
    void sample(const Binding &, double frame, float blend, RigPose &,
                bool withMorphs = true) const;
    // Layered clips (for example an expression VMD) should affect facial tracks only.
    void sampleMorphs(const Binding &, double frame, float blend, RigPose &) const;
    Vec3 position(const std::wstring &bone, double frame) const;
    float gaitSpeed() const;
    struct WindowMotion
    {
        Vec3 origin, end;
        float averageHeight;
        bool behind, moving, forward;
        int sign;
    };
    WindowMotion window(float headHeight) const;
    std::vector<std::pair<int, float>> usualFace(const Binding &) const;
    double lastFrame() const
    {
        return last;
    }

  private:
    std::map<std::wstring, std::vector<BoneFrame>> bones;
    std::map<std::wstring, std::vector<MorphFrame>> morphs;
    std::map<std::wstring, std::vector<IKFrame>> iks;
    double last = 0;
};
} // namespace mmp::qtapp
