// SPDX-License-Identifier: MIT
// Original Speech.cpp spelling-to-mora conversion and MotionTraceEditor mouth curves.
#pragma once
#include "../../third_party/LipSyncCore.hpp"
#include <QString>
#if defined(Q_OS_WIN) && defined(_MSC_VER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <QtCore/qt_windows.h>

// The Automation header depends on the Windows SDK base types (GUID, LCID and DWORD).
#include <objbase.h>
#include <oleauto.h>
#include <wrl/client.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#endif
namespace mmp::qtapp::spoken
{
#if defined(Q_OS_WIN) && defined(_MSC_VER)
// The IME's language interface (msime.h, not part of the Windows SDK).
MIDL_INTERFACE("019F7152-E6DB-11d0-83C3-00C04FDDB82E")
IFELanguage : public IUnknown
{
  public:
    virtual HRESULT STDMETHODCALLTYPE Open() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetJMorphResult(DWORD, DWORD, INT, const WCHAR *, DWORD *,
                                                      void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConversionModeCaps(DWORD *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPhonetic(BSTR text, LONG start, LONG length,
                                                  BSTR * phonetic) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConversion(BSTR text, LONG start, LONG length,
                                                    BSTR * result) = 0;
};

// Opened once, on the thread that first asks (the UI thread).
inline IFELanguage *Ime()
{
    static Microsoft::WRL::ComPtr<IFELanguage> ime;
    static bool tried = false;
    if (!tried)
    {
        tried = true;
        struct ComThread
        {
            HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            ~ComThread()
            {
                if (SUCCEEDED(result))
                    CoUninitialize();
            }
        };
        static thread_local ComThread apartment;
        (void)apartment;
        CLSID clsid{};
        if (SUCCEEDED(CLSIDFromProgID(L"MSIME.Japan", &clsid)) &&
            SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                       __uuidof(IFELanguage),
                                       reinterpret_cast<void **>(ime.GetAddressOf()))) &&
            FAILED(ime->Open()))
            ime.Reset();
    }
    return ime.Get();
}

#endif

inline bool IsKana(wchar_t c)
{
    return (c >= 0x3041 && c <= 0x309F) || (c >= 0x30A0 && c <= 0x30FF);
}

// Without the IME: kana and punctuation as they are, anything else two syllables
// whose vowels vary with the character.
inline std::wstring Guess(const std::wstring &text)
{
    static constexpr const wchar_t *Syllables[] = {L"か", L"き", L"く", L"け", L"こ"};
    std::wstring out;
    for (const wchar_t c : text)
    {
        if (IsKana(c) || std::iswspace(c) ||
            std::wstring(L"、。！？!?,.ー〜").find(c) != std::wstring::npos)
        {
            out += c;
            continue;
        }
        if (c >= L'0' && c <= L'9')
        {
            out += L"いち";
            continue;
        }
        if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'))
        {
            out += Syllables[c % 5];
            continue;
        }
        if (c >= 0x4E00 && c <= 0x9FFF)
        {
            out += Syllables[c % 5];
            out += Syllables[(c / 5) % 5];
        }
    }
    return out;
}

inline bool IsLatin(wchar_t c)
{
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

// An English word as the mouth says it, roughly: each vowel sound (a vowel letter, a
// common pair of them, or y after a consonant) becomes one kana with that vowel, and a
// word ending in m, b or p closes the lips (ん). A silent final e is left out.
inline std::wstring EnglishWord(std::wstring w)
{
    for (auto &c : w)
        c = static_cast<wchar_t>(std::towlower(c));
    auto vowel = [](wchar_t c) {
        return c == L'a' || c == L'e' || c == L'i' || c == L'o' || c == L'u';
    };
    if (w.size() > 2 && w.back() == L'e' && !vowel(w[w.size() - 2]) &&
        std::any_of(w.begin(), w.end() - 2, vowel))
        w.pop_back();
    struct Sound
    {
        const wchar_t *letters;
        const wchar_t *kana;
    };
    static constexpr Sound Pairs[] = {
        {L"oo", L"う"},   {L"ou", L"あう"}, {L"ow", L"あう"}, {L"oi", L"おい"}, {L"oy", L"おい"},
        {L"ai", L"えい"}, {L"ay", L"えい"}, {L"ee", L"い"},   {L"ea", L"い"},   {L"ie", L"い"},
        {L"ei", L"えい"}, {L"ey", L"えい"}, {L"oa", L"おう"}, {L"au", L"お"},   {L"aw", L"お"},
        {L"ue", L"う"},   {L"ew", L"う"},   {L"ui", L"う"}};
    std::wstring out;
    for (size_t i = 0; i < w.size();)
    {
        const auto pair = std::find_if(std::begin(Pairs), std::end(Pairs), [&](const Sound &p) {
            return w.compare(i, 2, p.letters) == 0;
        });
        if (pair != std::end(Pairs))
        {
            out += pair->kana;
            i += 2;
            continue;
        }
        const wchar_t c = w[i++];
        if (c == L'a')
            out += L"あ";
        else if (c == L'e')
            out += L"え";
        else if (c == L'i' || (c == L'y' && i > 1 && !vowel(w[i - 2])))
            out += L"い";
        else if (c == L'o')
            out += L"お";
        else if (c == L'u')
            out += L"う";
    }
    if (out.empty())
        return L"ん"; // hmm, shh
    if (const wchar_t last = w.back(); last == L'm' || last == L'b' || last == L'p')
        out += L"ん";
    return out;
}

inline std::wstring JapaneseReading(const std::wstring &text)
{
    if (text.empty())
        return {};
    // English words are converted separately. Convert their remaining ASCII
    // digits and punctuation locally so an unnecessary native Japanese
    // conversion cannot block silent speech on the UI thread.
    if (std::all_of(text.begin(), text.end(), [](wchar_t c) { return c >= 0 && c < 0x80; }))
        return Guess(text);
#if defined(Q_OS_WIN) && defined(_MSC_VER)
    if (IFELanguage *ime = Ime())
    {
        BSTR input = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
        BSTR reading = nullptr;
        const HRESULT hr = ime->GetPhonetic(input, 1, -1, &reading);
        SysFreeString(input);
        if (SUCCEEDED(hr) && reading)
        {
            std::wstring out(reading, SysStringLen(reading));
            SysFreeString(reading);
            if (!out.empty())
                return out;
        }
    }
#endif
    return Guess(text);
}

inline std::wstring HiraganaReading(const std::wstring &text)
{
    std::wstring out, other;
    auto flush = [&] {
        out += JapaneseReading(other);
        other.clear();
    };
    for (size_t i = 0; i < text.size();)
    {
        if (!IsLatin(text[i]))
        {
            other += text[i++];
            continue;
        }
        size_t end = i;
        while (end < text.size() &&
               (IsLatin(text[end]) ||
                (text[end] == L'\'' && end + 1 < text.size() && IsLatin(text[end + 1]))))
            ++end;
        flush();
        out += EnglishWord(text.substr(i, end - i));
        i = end;
    }
    flush();
    return out;
}

class SilentMouth
{
  public:
    QString text;
    double duration = 0;
    void set(const QString &next)
    {
        if (text == next)
            return;
        text = next;
        using namespace MotionTraceEditor::LipSyncCore;
        const auto chunk = text.toStdWString();
        const bool english = std::count_if(chunk.begin(), chunk.end(), IsLatin) * 3 >
                             static_cast<std::ptrdiff_t>(chunk.size());
        std::vector<LyricEvent> events;
        int frame = 0;
        for (auto mora : SplitMorae(HiraganaReading(chunk)))
        {
            if (mora == L"！")
                mora = L"!";
            if (mora == L"？")
                mora = L"?";
            if (IsRestText(mora))
            {
                events.push_back({frame, mora});
                frame += mora == L"," || mora == L"、" ? 4 : 8;
            }
            else if (IsSupportedLyricToken(mora))
            {
                events.push_back({frame, mora});
                frame += english ? 6 : 4;
            }
        }
        duration = std::max(.16, frame / 30.);
        for (auto &c : curves)
            c.clear();
        for (const auto &p : GenerateMorphPoints(std::move(events), .8f))
            curves.at(size_t(p.vowel)).push_back({float(p.frame), p.value});
    }
    std::array<float, 6> sample(double t) const
    {
        std::array<float, 6> out{};
        for (size_t i = 0; i < 6; ++i)
        {
            const auto &c = curves[i];
            const auto frame = float(t * 30.);
            auto b = std::upper_bound(c.begin(), c.end(), frame,
                                      [](float x, const auto &k) { return x < k.first; });
            if (b == c.begin())
                continue;
            const auto a = std::prev(b);
            out[i] = b == c.end() ? a->second
                                  : a->second + (b->second - a->second) * (frame - a->first) /
                                                    std::max(.001f, b->first - a->first);
        }
        return out;
    }

  private:
    std::array<std::vector<std::pair<float, float>>, 6> curves;
};
} // namespace mmp::qtapp::spoken
