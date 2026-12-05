// SPDX-License-Identifier: MIT
#include "VmdMotion.hpp"
#include <mmp/runtime3d/Math.hpp>
#include <QFile>
#include <QtEndian>
#include <bit>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace mmp::qtapp
{
namespace
{
class TrackNameDecoder
{
#ifndef _WIN32
    iconv_t decoder = iconv_open("UTF-8", "CP932");

  public:
    TrackNameDecoder()
    {
        if (decoder == iconv_t(-1))
            throw AssetError("CP932 VMD name decoder unavailable");
    }
    ~TrackNameDecoder()
    {
        iconv_close(decoder);
    }
#endif
  public:
    std::wstring decode(QByteArrayView field)
    {
        const auto zero = field.indexOf('\0');
        const auto length = zero < 0 ? field.size() : zero;
        if (length == 0)
            return {};
#ifdef _WIN32
        wchar_t out[32];
        const int size = MultiByteToWideChar(932, 0, field.data(), int(length), out, 32);
        return std::wstring(out, size);
#else
        char buffer[64]{};
        char *out = buffer;
        char *in = const_cast<char *>(field.data());
        size_t remaining = size_t(length), space = sizeof(buffer);
        iconv(decoder, nullptr, nullptr, nullptr, nullptr);
        if (iconv(decoder, &in, &remaining, &out, &space) == size_t(-1))
            return {};
        return QString::fromUtf8(buffer, out - buffer).toStdWString();
#endif
    }
};

uint32_t word(const char *src)
{
    return qFromLittleEndian<quint32>(src);
}
float scalar(const char *src)
{
    float f = std::bit_cast<float>(word(src));
    if (!std::isfinite(f))
        throw AssetError("non-finite VMD key");
    return f;
}

float bezier(float t, float p1, float p2)
{
    const float s = 1.f - t;
    return (3 * s * s * p1 + 3 * s * t * p2 + t * t) * t;
}

float eased(const std::array<unsigned char, 16> &curve, int axis, float x)
{
    if (x <= 0 || x >= 1 || (curve[axis] == curve[axis + 4] && curve[axis + 8] == curve[axis + 12]))
        return x;
    const auto control = [&](int i) { return std::min(127, int(curve[axis + i])) / 127.f; };
    const float x1 = control(0), x2 = control(8);
    float low = 0, high = 1;
    for (int i = 0; i < 15; ++i)
    {
        const float mid = (low + high) * .5f;
        if (bezier(mid, x1, x2) < x)
            low = mid;
        else
            high = mid;
    }
    return bezier((low + high) * .5f, control(4), control(12));
}

const auto interpolateBone = [](const auto &a, const auto &b, float t) {
    const auto p = a.key.position, delta = b.key.position - p;
    return RigBoneKey{SlerpRotation(a.key.rotation, b.key.rotation, eased(b.curves, 3, t)),
                      {p.x + delta.x * eased(b.curves, 0, t), p.y + delta.y * eased(b.curves, 1, t),
                       p.z + delta.z * eased(b.curves, 2, t)}};
};

template <class Keys, class Interpolate>
auto sampleKeys(const Keys &keys, double frame, Interpolate interpolate)
{
    const auto right = std::upper_bound(keys.begin(), keys.end(), frame,
                                        [](double t, const auto &key) { return t < key.frame; });
    if (right == keys.begin())
        return interpolate(*right, *right, 0.f);
    const auto &a = *std::prev(right);
    if (right == keys.end())
        return interpolate(a, a, 0.f);
    return interpolate(a, *right, float((frame - a.frame) / (right->frame - a.frame)));
}
} // namespace

VmdMotion::VmdMotion(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024)
        throw AssetError("cannot open VMD or file exceeds 64 MiB");
    const auto bytes = file.readAll();
    if (bytes.size() < 54 || !bytes.startsWith("Vocaloid Motion Data 0002"))
        throw AssetError("expected a VMD 0002 file");
    qsizetype pos = 50;
    auto count = [&](int recordSize) {
        if (bytes.size() - pos < 4)
            throw AssetError("truncated VMD track count");
        const uint32_t total = word(bytes.constData() + pos);
        pos += 4;
        if (total > (bytes.size() - pos) / recordSize)
            throw AssetError("truncated VMD tracks");
        return total;
    };
    TrackNameDecoder decoder;
    std::map<QByteArray, std::wstring> names;
    auto nameOf = [&](const char *record, int length = 15) -> const std::wstring & {
        QByteArray field(record, length);
        auto [it, added] = names.try_emplace(field);
        if (added)
            it->second = decoder.decode(field);
        return it->second;
    };
    const auto boneCount = count(111);
    for (uint32_t i = 0; i < boneCount; ++i, pos += 111)
    {
        const char *r = bytes.constData() + pos;
        BoneFrame key;
        key.frame = word(r + 15);
        key.key.position = {scalar(r + 19), scalar(r + 23), scalar(r + 27)};
        key.key.rotation =
            Normalize(Quat{scalar(r + 31), scalar(r + 35), scalar(r + 39), scalar(r + 43)});
        std::copy_n(r + 47, 16, key.curves.begin());
        bones[nameOf(r)].push_back(key);
        last = std::max(last, double(key.frame));
    }
    const auto morphCount = count(23);
    for (uint32_t i = 0; i < morphCount; ++i, pos += 23)
    {
        const char *r = bytes.constData() + pos;
        MorphFrame key{word(r + 15), scalar(r + 19)};
        morphs[nameOf(r)].push_back(key);
        last = std::max(last, double(key.frame));
    }
    // Older clips may end after morphs. Later sections precede the variable-size
    // model/IK records and must be consumed before reading the authored switches.
    for (const int size : {61, 28, 9})
        if (pos < bytes.size()) { const auto total = count(size); pos += qsizetype(total) * size; }
    if (pos < bytes.size())
    {
        const auto total = count(9);
        for (uint32_t i = 0; i < total; ++i)
        {
            if (bytes.size() - pos < 9) throw AssetError("truncated VMD IK frame");
            const auto frame = word(bytes.constData() + pos);
            pos += 5; // frame number and model visibility
            const auto entries = count(21);
            for (uint32_t j = 0; j < entries; ++j, pos += 21)
            {
                const char *record = bytes.constData() + pos;
                iks[nameOf(record, 20)].push_back({frame, record[20] != 0});
            }
            last = std::max(last, double(frame));
        }
    }
    if (bones.empty() && morphs.empty() && iks.empty())
        throw AssetError("VMD contains no bone, facial or IK tracks");
    auto order = [](auto &tracks) {
        for (auto &[name, keys] : tracks)
            std::stable_sort(keys.begin(), keys.end(),
                             [](const auto &a, const auto &b) { return a.frame < b.frame; });
    };
    order(bones);
    order(morphs);
    order(iks);
}

VmdMotion::Binding VmdMotion::bind(const RigDescription &rig) const
{
    Binding binding;
    std::map<int, Binding::Bone> byIndex;
    for (const auto &[name, index] : rig.boneAliases)
    {
        auto &bone = byIndex.try_emplace(index, Binding::Bone{index, nullptr}).first->second;
        if (auto found = bones.find(name); found != bones.end())
            bone.track = &found->second;
        if (auto found = iks.find(name); found != iks.end())
            bone.ikTrack = &found->second;
    }
    // Some baked FK exports leave neutral foot IK keys and a default all-on
    // display record. A complete animated thigh/knee/ankle chain owns that leg;
    // genuine IK target motion, nonzero planted targets and switches retain IK.
    const auto neutralTarget = [](const Binding::Bone &bone) {
        return !bone.track || std::all_of(bone.track->begin(), bone.track->end(), [](const auto &key) {
            return Length(key.key.position) < 1e-6f && std::abs(key.key.rotation.w) > 1.f - 1e-6f;
        });
    };
    const auto switches = [](const Binding::Bone &bone) {
        return bone.ikTrack && std::any_of(bone.ikTrack->begin(), bone.ikTrack->end(),
            [](const auto &key) { return key.frame != 0 || !key.enabled; });
    };
    const auto animated = [](const Binding::Bone &bone) {
        return bone.track && std::any_of(bone.track->begin(), bone.track->end(), [&](const auto &key) {
            const auto &first = bone.track->front().key;
            const auto &q = key.key.rotation; const auto &r = first.rotation;
            return Length(key.key.position - first.position) > 1e-5f ||
                   std::abs(q.x*r.x+q.y*r.y+q.z*r.z+q.w*r.w) < 1.f - 1e-6f;
        });
    };
    const auto find = [&](const std::wstring &name) -> Binding::Bone * {
        auto alias = rig.boneAliases.find(name);
        return alias == rig.boneAliases.end() ? nullptr : &byIndex.at(alias->second);
    };
    const auto parentMovesTarget = [&](const Binding::Bone &target, const Binding::Bone *parent) {
        if (!parent || (neutralTarget(*parent) && !switches(*parent))) return false;
        int node = rig.bones.at(size_t(target.index)).parent;
        for (size_t visits = 0; node >= 0 && visits < rig.bones.size(); ++visits)
        {
            if (node == parent->index) return true;
            node = rig.bones.at(size_t(node)).parent;
        }
        return false;
    };
    for (const std::wstring side : {L"左", L"右"})
    {
        auto *target = find(side + L"足ＩＫ");if (!target) target = find(side + L"足IK");
        auto *parent = find(side + L"足IK親");if (!parent) parent = find(side + L"足ＩＫ親");
        auto *thigh = find(side + L"足"), *knee = find(side + L"ひざ"), *ankle = find(side + L"足首");
        if (!target || !thigh || !knee || !ankle || !neutralTarget(*target) || switches(*target) || parentMovesTarget(*target, parent) ||
            !animated(*thigh) || !animated(*knee) || !animated(*ankle)) continue;
        target->bakedLeg = true;
        auto *toe = find(side + L"つま先ＩＫ");if (!toe) toe = find(side + L"つま先IK");
        if (toe && neutralTarget(*toe) && !switches(*toe)) toe->bakedLeg = true;
    }
    // Apply the original host's T-to-A correction only to VMD keys. The procedural
    // generator already measures the skeleton's actual rest angles during Setup.
    constexpr float degrees = 3.14159265f / 180;
    for (const auto &[side, sign] : {std::pair{L"左", -1.f}, std::pair{L"右", 1.f}})
    {
        auto arm = rig.boneAliases.find(std::wstring(side) + L"腕");
        auto elbow = rig.boneAliases.find(std::wstring(side) + L"ひじ");
        if (elbow == rig.boneAliases.end())
            elbow = rig.boneAliases.find(std::wstring(side) + L"肘");
        if (arm == rig.boneAliases.end() || elbow == rig.boneAliases.end())
            continue;
        const auto along = rig.bones.at(size_t(elbow->second)).position -
                           rig.bones.at(size_t(arm->second)).position;
        const float rest = std::atan2(-along.y, std::abs(along.x));
        if (rest >= 20 * degrees || Length(along) < 1e-6f)
            continue;
        const Quat correction = AxisAngle({0, 0, 1}, sign * (35 * degrees - rest));
        for (auto &[index, bone] : byIndex)
        {
            int parent = index;
            for (size_t n = 0; parent >= 0 && n < rig.bones.size(); ++n)
            {
                if (parent == arm->second)
                {
                    bone.post = correction;
                    if (index != parent)
                        bone.pre = Conjugate(correction);
                    break;
                }
                parent = rig.bones.at(size_t(parent)).parent;
            }
        }
    }
    for (const auto &[index, bone] : byIndex)
        binding.bones.push_back(bone);
    for (const auto &[name, keys] : morphs)
        if (auto mapped = rig.morphAliases.find(name); mapped != rig.morphAliases.end())
            binding.morphs.push_back({mapped->second, &keys});
    return binding;
}

Vec3 VmdMotion::position(const std::wstring &name, double frame) const
{
    const auto found = bones.find(name);
    return found == bones.end() ? Vec3{}
                                : sampleKeys(found->second, frame, interpolateBone).position;
}
float VmdMotion::gaitSpeed() const
{
    if (last < 8)
        return 0;
    // Bound the analysis cost even if the file has sparse keys millions of frames apart.
    const int steps = int(std::min(last, 32768.));
    const double span = last / steps;
    double distance = 0, frames = 0;
    for (const auto &side : {std::wstring(L"左"), std::wstring(L"右")})
    {
        auto foot = side + L"足ＩＫ";
        if (!bones.contains(foot))
            foot = side + L"足IK";
        if (!bones.contains(foot))
            return 0;
        std::vector<Vec3> track;
        track.reserve(size_t(steps + 1));
        float low = 1e30f;
        for (int i = 0; i <= steps; ++i)
        {
            auto point = position(foot, i * span);
            low = std::min(low, point.y);
            track.push_back(point);
        }
        for (int i = 1; i <= steps; ++i)
            if (track[i].y <= low + .05f && track[i - 1].y <= low + .05f)
            {
                distance += track[i].z - track[i - 1].z;
                frames += span;
            }
    }
    return frames >= 6 ? float(std::abs(distance) * 30. / frames) : 0.f;
}
VmdMotion::WindowMotion VmdMotion::window(float headHeight) const
{
    auto origin = position(L"センター", 0), end = position(L"センター", last) - origin;
    double sum = 0;
    int steps = int(std::clamp(last, 1., 32768.));
    for (int i = 0; i <= steps; ++i)
    {
        double frame = i * last / steps;
        sum += position(L"センター", frame).y + position(L"グルーブ", frame).y;
    }
    float h = float(sum / (steps + 1));
    bool forward = std::abs(end.z) >= std::abs(end.x);
    return {origin,
            end,
            h,
            h < -.6f * headHeight,
            std::hypot(end.x, end.z) > .1f * headHeight,
            forward,
            (forward ? -end.z : end.x) >= 0 ? 1 : -1};
}
std::vector<std::pair<int, float>> VmdMotion::usualFace(const Binding &binding) const
{
    std::vector<std::pair<int, float>> result;
    for (const auto &m : binding.morphs)
        for (const auto &key : *m.track)
        {
            if (key.frame != 0)
                break;
            if (key.weight > 0)
                result.emplace_back(m.index, key.weight);
        }
    return result;
}
void VmdMotion::sample(const Binding &binding, double frame, float blend, RigPose &pose,
                       bool withMorphs) const
{
    for (const auto &bone : binding.bones)
    {
        RigBoneKey value;
        if (bone.track)
            value = sampleKeys(*bone.track, frame, interpolateBone);
        auto &key = pose.boneKeys.at(size_t(bone.index));
        key.rotation =
            SlerpRotation(key.rotation, bone.pre * value.rotation * bone.post, blend);
        key.position = Lerp(key.position, value.position, blend);
        if (blend >= .5f)
        {
            key.ikEnabled = true;
            if (bone.ikTrack)
            {
                const auto next = std::upper_bound(bone.ikTrack->begin(), bone.ikTrack->end(), frame,
                    [](double t, const auto &ik) { return t < ik.frame; });
                key.ikEnabled = next == bone.ikTrack->begin() ? true : std::prev(next)->enabled;
            }
            if (bone.bakedLeg) key.ikEnabled = false;
        }
    }
    if (withMorphs)
        sampleMorphs(binding, frame, blend, pose);
}
void VmdMotion::sampleMorphs(const Binding &binding, double frame, float blend,
                             RigPose &pose) const
{
    for (const auto &morph : binding.morphs)
    {
        auto &key = pose.morphKeys.at(size_t(morph.index));
        const float value =
            sampleKeys(*morph.track, frame, [](const auto &a, const auto &b, float t) {
                return a.weight + (b.weight - a.weight) * t;
            });
        key.value += (value - key.value) * blend;
        key.active = true;
    }
}
} // namespace mmp::qtapp
