#pragma once
#include <QHostAddress>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace MikuMikuDesktopPerch::Visit
{
struct Picture
{
    std::vector<std::uint8_t> pixels; // premultiplied BGRA, width * height * 4
    int width = 0, height = 0;
    float feetX = 0, feetY = 0, headX = 0, headY = 0, pixelsPerMetre = 1, x = 0, floorHalf = 0;
    std::uint32_t number = 0;
};
void Shrink(Picture &picture, int maxHeight);
void ShrinkBy(Picture &picture, double factor);
enum class Status
{
    Off,
    Listening,
    Connecting,
    Connected,
    Closed
};
bool AtHome(const QHostAddress &address);
struct Host
{
    std::wstring character, computer, address;
};

// Use on the constructing thread, which must have a running Qt event loop.
class Finder
{
  public:
    Finder();
    ~Finder();
    Finder(const Finder &) = delete;
    Finder &operator=(const Finder &) = delete;
    void Start(unsigned short port, double seconds = 1.2);
    bool Searching() const;
    std::vector<Host> Hosts() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// The API keeps the upstream value types; sockets and timers run asynchronously in Qt.
// Use on the constructing thread. Close synchronously cancels pending callbacks and I/O.
class Link
{
  public:
    Link();
    ~Link();
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;
    bool Listen(const std::wstring &where, const std::wstring &code, const std::wstring &name,
                std::wstring &error);
    bool Join(const std::wstring &address, const std::wstring &code, const std::wstring &name,
              std::wstring &error);
    std::wstring Code() const;
    static std::wstring NormalCode(const std::wstring &typed);
    static constexpr const wchar_t *HomeCode = L"MMDPHOME";
    static constexpr unsigned short DefaultPort = 50505;
    static constexpr int FaceMost = 256;
    void Close();
    Status State() const;
    std::wstring Problem() const;
    std::wstring PeerName() const;
    std::wstring Where() const;
    void SendPicture(const Picture &picture);
    void SendChat(const std::wstring &text);
    bool TakePicture(Picture &picture);
    std::vector<std::wstring> TakeChats();
    void SetVideo(bool canDecode);
    bool PeerVideo() const;
    void SendVideo(const Picture &marks, const std::vector<std::uint8_t> &coded);
    struct Coded
    {
        Picture marks;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Coded> TakeVideo();
    size_t VideoBacklog() const;
    void AskForKey();
    bool TakeKeyRequest();
    bool TakeVideoGap();
    void SetAway(bool away);
    bool PeerHere() const;
    void SendFace(const std::vector<std::uint8_t> &pixels, int side);
    bool PeerFace(std::vector<std::uint8_t> &pixels, int &side) const;
    void SendGame(const std::vector<std::uint8_t> &body);
    std::vector<std::vector<std::uint8_t>> TakeGame();
    struct Counts
    {
        std::uint64_t sentBytes = 0, receivedBytes = 0, videoBytes = 0;
        std::uint32_t sentPictures = 0, receivedPictures = 0, droppedPictures = 0, sentVideo = 0,
                      receivedVideo = 0, keysAsked = 0;
    };
    Counts Totals() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace MikuMikuDesktopPerch::Visit
