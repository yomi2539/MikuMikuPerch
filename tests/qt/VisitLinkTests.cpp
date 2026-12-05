#include "VisitCrypto.hpp"
#include "VisitLink.hpp"
#include "VisitVideo.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QThread>
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>
using namespace MikuMikuDesktopPerch::Visit;
namespace
{
void require(bool value, const char *what)
{
    if (!value)
        throw std::runtime_error(what);
}
void wait(const std::function<bool()> &done, const char *what, int timeout = 3000)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < timeout)
    {
        if (done())
            return;
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    require(false, what);
}
Picture picture()
{
    Picture p;
    p.width = 4;
    p.height = 2;
    p.feetX = 2;
    p.feetY = 2;
    p.headX = 2;
    p.headY = 0;
    p.pixelsPerMetre = 200;
    p.floorHalf = 3;
    p.x = -0.4f;
    p.number = 42;
    p.pixels = {0, 0, 0, 0,   10, 20, 30, 255, 20, 30, 40, 128, 0, 0, 0, 0,
                1, 2, 3, 255, 0,  0,  0,  0,   0,  0,  0,  0,   2, 3, 4, 255};
    return p;
}
// An independent wire client: literal framing, greetings and picture runs exercise
// the production boundary against the Windows protocol, rather than a second Link.
struct WirePeer
{
    QTcpSocket socket;
    Crypto::Cipher seal, open;
    Link &host;
    WirePeer(Link &listener, bool video = false) : host(listener)
    {
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost("127.0.0.1",
                             std::stoi(host.Where().substr(host.Where().rfind(L':') + 1)));
        wait([&] { return socket.state() == QAbstractSocket::ConnectedState; },
             "wire client connects");
        const auto theirs = take();
        require(theirs.size() == 86 && theirs.left(6) == "MMDPV9",
                "wire hello uses exact MMDPV9 framing");
        Crypto::KeyPair key;
        require(key.Make(), "wire peer makes P256 key");
        QByteArray hello = "MMDPV9";
        hello.append(reinterpret_cast<const char *>(key.Public().data()), 64);
        for (int i = 0; i < 16; ++i)
            hello.append(static_cast<char>(i));
        writeFrame(hello);
        Crypto::PublicKey publicKey{};
        std::memcpy(publicKey.data(), theirs.constData() + 6, 64);
        Crypto::Bytes32 shared{};
        require(key.Agree(publicKey, shared), "wire peer agrees key");
        static const char label[] = "MikuMikuDesktopPerch visit keys v6";
        const auto master = Crypto::Hmac(shared, {{label, sizeof(label) - 1},
                                                  {"MMDPHOME", 8},
                                                  {theirs.data(), size_t(theirs.size())},
                                                  {hello.data(), size_t(hello.size())}});
        const auto proof = Crypto::Hmac(master, {{"joiner proves the code", 22}});
        writeFrame(QByteArray(reinterpret_cast<const char *>(proof.data()), 32));
        const auto response = take();
        const auto expected = Crypto::Hmac(master, {{"waiter proves the code", 22}});
        require(response.size() == 32 &&
                    Crypto::Same(reinterpret_cast<const std::uint8_t *>(response.data()),
                                 expected.data(), 32),
                "Windows-compatible proof and transcript order");
        require(seal.Set(Crypto::Hmac(master, {{"joiner to waiter", 16}})) &&
                    open.Set(Crypto::Hmac(master, {{"waiter to joiner", 16}})),
                "wire directions use exact labels");
        QByteArray greeting = QByteArray::fromHex("010077006900720065003cd8b5df");
        greeting[1] = video ? 1 : 0;
        send(greeting);
        const auto greetingBytes = take();
        std::vector<std::uint8_t> plain;
        require(open.Open(reinterpret_cast<const std::uint8_t *>(greetingBytes.data()),
                          greetingBytes.size(), plain),
                "wire greeting decrypts at nonce zero");
        require(plain.size() == 14 &&
                    QByteArray(reinterpret_cast<const char *>(plain.data()), plain.size()) ==
                        QByteArray::fromHex("010068006f00730074003cd8b5df"),
                "host greeting uses literal UTF16LE surrogate pair");
        wait([&] { return host.State() == Status::Connected; },
             "wire peer authenticates and greets");
        require(host.PeerName() == L"wire\U0001f3b5", "literal wire UTF16 greeting is portable");
    }
    QByteArray take()
    {
        wait([&] { return socket.bytesAvailable() >= 4; }, "wire frame length arrives");
        const auto header = socket.read(4);
        const auto *p = reinterpret_cast<const unsigned char *>(header.constData());
        const auto size = unsigned(p[0]) | (unsigned(p[1]) << 8) | (unsigned(p[2]) << 16) |
                          (unsigned(p[3]) << 24);
        require(size <= 8u << 20, "bounded fixture frame");
        wait([&] { return socket.bytesAvailable() >= size; }, "wire frame body arrives");
        return socket.read(size);
    }
    void writeFrame(const QByteArray &body)
    {
        QByteArray frame;
        for (int i = 0; i < 4; ++i)
            frame.append(static_cast<char>(unsigned(body.size()) >> (i * 8)));
        frame += body;
        socket.write(frame);
    }
    void send(const QByteArray &plain)
    {
        std::vector<std::uint8_t> sealed;
        require(
            seal.Seal(reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size(), sealed),
            "seal wire message");
        writeFrame(QByteArray(reinterpret_cast<const char *>(sealed.data()), sealed.size()));
    }
};
void wireChecks()
{
    const auto listen = [](Link &host) {
        std::wstring error;
        require(host.Listen(L"127.0.0.1:0", L"", L"host\U0001f3b5", error), "wire-test listener");
    };
    // number=17, x=0, half-floor=1.5, scale=100, feet/head=(1,1)/(1,0), size=2x1.
    const auto marks = QByteArray::fromHex(
        "11000000000000000000c03f0000c8420000803f0000803f0000803f0000000002000100");
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        peer.send(QByteArray::fromHex("0363006800610074003cd8b5df"));
        peer.send(QByteArray(1, char(2)) + marks + QByteArray::fromHex("0100010001020380"));
        Picture p;
        std::vector<std::wstring> chats;
        wait(
            [&] {
                if (chats.empty())
                    chats = host.TakeChats();
                if (p.pixels.empty())
                    host.TakePicture(p);
                return !chats.empty() && !p.pixels.empty();
            },
            "literal chat and picture arrive");
        require(chats == std::vector<std::wstring>{L"chat\U0001f3b5"},
                "literal UTF16 chat is decoded");
        require(p.width == 2 && p.height == 1 &&
                    p.pixels == std::vector<std::uint8_t>{0, 0, 0, 0, 1, 2, 3, 128} &&
                    p.number == 17 && p.pixelsPerMetre == 100 && p.floorHalf == 1.5f,
                "literal little-endian marks and RLE are decoded");
        for (int i = 0; i < 100; ++i)
            peer.send(QByteArray::fromHex("037800"));
        std::vector<std::wstring> burst;
        wait(
            [&] {
                auto lines = host.TakeChats();
                burst.insert(burst.end(), lines.begin(), lines.end());
                return !burst.empty();
            },
            "chat burst processed");
        require(burst.size() <= 5 && host.State() == Status::Connected,
                "chat flooding is dropped within the allowed burst");
    }
    for (const auto &malformed : {QByteArray::fromHex("03ff"), QByteArray::fromHex("09"),
                                  QByteArray::fromHex("0702"), QByteArray::fromHex("06"),
                                  QByteArray(1, char(2)) + marks + QByteArray::fromHex("00000000")})
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        peer.send(malformed);
        wait([&] { return host.State() == Status::Closed; },
             "authenticated malformed message closes the line");
        require(!host.Problem().empty(), "malformed message closure explains the failure");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        for (int i = 0; i < 41; ++i)
            peer.send(QByteArray::fromHex("0601"));
        wait([&] { return host.State() == Status::Closed; },
             "game flooding exceeds the allowed burst and closes the line");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host, true);
        auto videoMarks = marks;
        videoMarks.replace(32, 4, QByteArray::fromHex("00040002")); // 1024 x 512 is forbidden
        peer.send(QByteArray(1, char(4)) + videoMarks + QByteArray::fromHex("000000016588"));
        wait([&] { return host.State() == Status::Closed; },
             "video marks with wrong fixed dimensions are refused");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host, true);
        auto videoMarks = marks;
        videoMarks.replace(32, 4, QByteArray::fromHex("00044002")); // 1024 x 576
        for (int i = 0; i < 121; ++i)
            peer.send(QByteArray(1, char(4)) + videoMarks + QByteArray::fromHex("000000016588"));
        bool gap = false;
        wait(
            [&] {
                gap = host.TakeVideoGap();
                return gap;
            },
            "untaken video frame bound records a stream gap");
        require(host.TakeVideo().size() < 120 && host.State() == Status::Connected,
                "video backlog is bounded without closing a usable visit");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        peer.socket.write(QByteArray::fromHex("ffffffff"));
        wait([&] { return host.State() == Status::Closed; },
             "oversized sealed frame rejected before reading body");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        std::vector<std::uint8_t> sealed;
        const std::uint8_t chat[] = {3, 'x', 0};
        require(peer.seal.Seal(chat, sizeof(chat), sealed), "seal replay fixture");
        const QByteArray packet(reinterpret_cast<const char *>(sealed.data()), sealed.size());
        peer.writeFrame(packet);
        peer.writeFrame(packet);
        wait([&] { return host.State() == Status::Closed; },
             "wire replay is rejected by the implicit nonce sequence");
    }
    {
        Link host;
        listen(host);
        WirePeer peer(host);
        auto bigMarks = marks;
        bigMarks.replace(32, 4,
                         QByteArray::fromHex("0008ff03")); // 2048 x 1023, within 8 MiB packed
        QByteArray big(1, char(2));
        big += bigMarks;
        QByteArray row(2048 * 4, char(255));
        for (int y = 0; y < 1023; ++y)
        {
            big += QByteArray::fromHex("00000008");
            big += row;
        }
        std::vector<std::uint8_t> sealed;
        require(
            peer.seal.Seal(reinterpret_cast<const std::uint8_t *>(big.data()), big.size(), sealed),
            "seal maximum-size picture");
        QByteArray frame;
        for (int i = 0; i < 4; ++i)
            frame.append(static_cast<char>(unsigned(sealed.size()) >> (i * 8)));
        frame += QByteArray(reinterpret_cast<const char *>(sealed.data()), sealed.size());
        const auto before = host.Totals().receivedBytes;
        peer.socket.write(frame.left(256));
        wait([&] { return host.Totals().receivedBytes >= before + 256; },
             "partial large frame reaches receive buffer");
        peer.socket.write(frame.mid(256));
        peer.send(QByteArray::fromHex("084000") + QByteArray(64 * 64 * 4, char(255)));
        Picture p;
        std::vector<std::uint8_t> face;
        int side = 0;
        wait(
            [&] {
                if (p.pixels.empty())
                    host.TakePicture(p);
                return !p.pixels.empty() && host.PeerFace(face, side);
            },
            "a coalesced frame after a large picture stays within receive bounds", 5000);
        require(p.width == 2048 && p.height == 1023 && side == 64 &&
                    host.State() == Status::Connected,
                "large valid frames are parsed before accepting the following bytes");
    }
}
void run()
{
    for (const char *address :
         {"10.1.2.3", "172.16.0.1", "172.31.255.254", "192.168.2.3", "169.254.0.1", "127.1.2.3",
          "::1", "fe80::1", "fd12::1", "::ffff:192.168.1.1"})
        require(AtHome(QHostAddress(QString::fromLatin1(address))), "accept LAN address");
    for (const char *address : {"8.8.8.8", "172.15.0.1", "172.32.0.1", "0.0.0.0", "224.0.0.1",
                                "::", "2001:4860:4860::8888", "ff02::1", "::ffff:8.8.8.8"})
        require(!AtHome(QHostAddress(QString::fromLatin1(address))),
                "reject internet, unspecified and multicast addresses");
    require(Link::NormalCode(L" ａｂＣＤ-１２３４ ") == L"ABCD1234",
            "normalize fullwidth pairing code");
    // LAN discovery and connections must bypass any app/system Internet proxy.
    QNetworkProxy::setApplicationProxy(
        QNetworkProxy(QNetworkProxy::HttpProxy, "203.0.113.1", 8080));
    Link host, guest;
    std::wstring error;
    host.SetVideo(true);
    guest.SetVideo(true);
    require(host.Listen(L"127.0.0.1:0", L"ABCD1234", L"初音\U0001f3b5", error),
            "listen on actual ephemeral localhost port");
    require(host.Where() != L"127.0.0.1:0", "report bound TCP port");
    Finder finder;
    const auto port =
        static_cast<unsigned short>(std::stoi(host.Where().substr(host.Where().rfind(L':') + 1)));
    finder.Start(port, 0.4);
    wait([&] { return !finder.Searching(); }, "UDP finder finishes");
    const auto hosts = finder.Hosts();
    require(!hosts.empty() && hosts.front().character == L"初音\U0001f3b5",
            "real discovery preserves non-BMP UTF16 name");
    require(guest.Join(host.Where(), L"ABCD1234", L"巡音", error), "join real loopback listener");
    wait([&] { return host.State() == Status::Connected && guest.State() == Status::Connected; },
         "authenticated peers connect");
    require(guest.PeerName() == L"初音\U0001f3b5" && host.PeerName() == L"巡音",
            "UTF16LE greetings are wchar-width independent");
    require(host.PeerVideo() && guest.PeerVideo(), "greeting exchanges decoder capabilities");
    guest.SendChat(L"你好\U0001f3b5\n\u202e世界");
    guest.SendGame({6, 1, 2, 3});
    guest.SendPicture(picture());
    guest.SendPicture(picture());
    Picture received;
    std::vector<std::wstring> chats;
    std::vector<std::vector<std::uint8_t>> games;
    wait(
        [&] {
            if (chats.empty())
                chats = host.TakeChats();
            if (games.empty())
                games = host.TakeGame();
            if (received.pixels.empty())
                host.TakePicture(received);
            return !chats.empty() && !games.empty() && !received.pixels.empty();
        },
        "pictures, chat and game are delivered");
    require(chats == std::vector<std::wstring>{L"你好\U0001f3b5 世界"},
            "sanitize chat controls and preserve Unicode");
    require(games == std::vector<std::vector<std::uint8_t>>{{6, 1, 2, 3}},
            "game bytes retain order and format");
    require(received.pixels == picture().pixels && received.number == 42 && received.x == -0.4f,
            "transparent BGRA and picture metrics survive runs");
    require(guest.Totals().droppedPictures >= 1 && host.Totals().receivedPictures == 1,
            "pending picture is replaced before sending");
    std::vector<std::uint8_t> face(16 * 16 * 4, 200);
    for (size_t i = 3; i < face.size(); i += 4)
        face[i] = 128;
    guest.SendFace(face, 16);
    std::vector<std::uint8_t> seen;
    int side = 0;
    wait([&] { return host.PeerFace(seen, side); }, "face arrives");
    require(side == 16 && seen[0] == 128 && seen[3] == 128, "face clamps to premultiplied alpha");
    guest.AskForKey();
    wait([&] { return host.TakeKeyRequest(); }, "key request arrives");
    auto videoMarks = picture();
    videoMarks.width = VideoFrame::Width;
    videoMarks.height = VideoFrame::Height;
    videoMarks.pixels.clear();
    std::vector<std::uint8_t> videoBytes{0, 0, 0, 1, 0x65, 0x88};
#ifdef PERCH_VISIT_HAS_FFMPEG
    const bool videoAvailable = VideoAvailable();
    if (videoAvailable)
    {
        VideoEncoder encoder;
        require(encoder.Start(25, 600000, error), "transport-test encoder starts");
        VideoFrame video;
        video.pixels.assign(static_cast<size_t>(VideoFrame::Width) * VideoFrame::Height * 4, 0);
        std::vector<std::vector<std::uint8_t>> encoded;
        require(encoder.Encode(video, true, 0, encoded) && !encoded.empty(),
                "encode real transport frame");
        videoBytes = encoded.front();
    }
#endif
    guest.SendVideo(videoMarks, videoBytes);
    std::vector<Link::Coded> videoReceived;
    wait(
        [&] {
            videoReceived = host.TakeVideo();
            return !videoReceived.empty();
        },
        "coded video crosses encrypted TCP");
    require(videoReceived.size() == 1 && videoReceived.front().bytes == videoBytes &&
                videoReceived.front().marks.number == 42,
            "coded bytes and marks retain order");
#ifdef PERCH_VISIT_HAS_FFMPEG
    if (videoAvailable)
    {
        VideoDecoder decoder;
        std::vector<VideoFrame> decoded;
        require(decoder.Start(error) &&
                    decoder.Decode(videoReceived.front().bytes.data(),
                                   videoReceived.front().bytes.size(), decoded) &&
                    decoded.size() == 1,
                "received H264 decodes without delay");
    }
#endif
    for (int i = 0; i < 121; ++i)
        guest.SendVideo(videoMarks, {0, 0, 0, 1, 0x65, 0x88});
    require(guest.VideoBacklog() <= 4u << 20 && guest.TakeKeyRequest() && guest.TakeVideoGap(),
            "outgoing frame backlog is bounded and asks for a fresh key");
    wait([&] { return host.PeerHere(); }, "automatic presence arrives");
    guest.SetAway(true);
    wait([&] { return !host.PeerHere(); }, "away presence arrives");
    guest.Close();
    wait([&] { return host.State() == Status::Closed; }, "peer close is observed");
    host.Close();
    require(host.State() == Status::Off, "close resets state");
    require(host.Listen(L"127.0.0.1:0", L"ABCD1234", L"host", error), "listen again after closing");
    Link wrong;
    require(wrong.Join(host.Where(), L"NOTTHECODE", L"wrong", error), "start a wrong-code attempt");
    wait([&] { return wrong.State() == Status::Closed; }, "wrong pairing code rejected");
    require(host.State() == Status::Listening, "bad handshake does not consume listener");
    wrong.Close();
    QTcpSocket invalid;
    invalid.setProxy(QNetworkProxy::NoProxy);
    invalid.connectToHost(QString::fromStdWString(host.Where()).section(':', 0, 0),
                          std::stoi(host.Where().substr(host.Where().rfind(L':') + 1)));
    wait([&] { return invalid.state() == QAbstractSocket::ConnectedState; },
         "malformed-client connect");
    invalid.write(QByteArray::fromHex("ffffff7f"));
    wait([&] { return invalid.state() == QAbstractSocket::UnconnectedState; },
         "oversized handshake rejected without allocating body");
    require(host.State() == Status::Listening, "malformed handshake leaves listener available");
    Link internet;
    require(!internet.Join(L"8.8.8.8:50505", L"", L"", error),
            "literal non-LAN join is rejected before connecting");
    host.Close();
    {
        Link dnsHost, dnsGuest;
        require(dnsHost.Listen(L"127.0.0.1:0", L"", L"host", error), "DNS-test listener");
        const auto portText = dnsHost.Where().substr(dnsHost.Where().rfind(L':'));
        require(dnsGuest.Join(L"localhost" + portText, L"", L"guest", error),
                "asynchronous LAN DNS join starts");
        // Windows resolves "localhost" to ::1 first and can spend ~2 seconds
        // refusing that address before the IPv4 fallback connects.
        wait(
            [&] {
                return dnsGuest.State() == Status::Connected &&
                       dnsHost.State() == Status::Connected;
            },
            "resolved addresses are validated and fallback connection works", 10000);
        dnsGuest.Close();
        dnsHost.Close();
        require(dnsGuest.Join(L"localhost" + portText, L"", L"guest", error),
                "start cancellable DNS lookup");
        dnsGuest.Close();
        QCoreApplication::processEvents();
        require(dnsGuest.State() == Status::Off, "close cancels lookup callbacks");
    }
    wireChecks();
    auto small = picture();
    ShrinkBy(small, 0.5);
    require(small.width == 2 && small.height == 1 && small.feetX == 1 &&
                small.pixelsPerMetre == 100,
            "shrinking rescales anchors and metric scale");
    std::puts("Visit link: real UDP/TCP and independent MMDPV9 client, LAN/DNS/proxy rules, "
              "Unicode, raw/video frames, bounded floods, replay rejection and recovery passed");
}
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try
    {
        run();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Visit link: %s\n", e.what());
        return 1;
    }
}
