#include "VisitLink.hpp"
#include "VisitCrypto.hpp"
#include "VisitVideo.hpp"
#include <QElapsedTimer>
#include <QHostInfo>
#include <QImage>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <optional>
#include <utility>

namespace MikuMikuDesktopPerch::Visit
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
enum Kind : std::uint8_t
{
    Hello = 1,
    PictureKind = 2,
    Chat = 3,
    Video = 4,
    KeyPlease = 5,
    Game = 6,
    Presence = 7,
    Face = 8
};
constexpr char Magic[] = "MMDPV9", FindMagic[] = "MMDPF1";
constexpr size_t HelloSize = 86, MarksSize = 36, Largest = (8u << 20) + 64, FindAskSize = 15;
constexpr int PictureMost = 2048;
constexpr size_t OtherBytesMost = 2u << 20, VideoBytesMost = 4u << 20;
size_t MostFor(std::uint8_t kind)
{
    switch (kind)
    {
    case Hello:
        return 193;
    case PictureKind:
        return 8u << 20;
    case Chat:
        return 1600;
    case Video:
        return 512u << 10;
    case KeyPlease:
        return 0;
    case Game:
        return 48;
    case Presence:
        return 1;
    case Face:
        return 2 + Link::FaceMost * Link::FaceMost * 4;
    default:
        return 0;
    }
}
struct Rate
{
    double perSecond = 1, burst = 1, tokens = -1;
    std::chrono::steady_clock::time_point last{};
    bool take()
    {
        const auto now = std::chrono::steady_clock::now();
        if (tokens < 0)
        {
            tokens = burst;
            last = now;
        }
        tokens =
            std::min(burst, tokens + std::chrono::duration<double>(now - last).count() * perSecond);
        last = now;
        if (tokens < 1)
            return false;
        --tokens;
        return true;
    }
};
void put16(Bytes &out, std::uint16_t value)
{
    out.push_back(value & 255);
    out.push_back(value >> 8);
}
void put32(Bytes &out, std::uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}
std::uint16_t get16(const std::uint8_t *p)
{
    return p[0] | static_cast<std::uint16_t>(p[1]) << 8;
}
std::uint32_t get32(const std::uint8_t *p)
{
    return qFromLittleEndian<std::uint32_t>(p);
}
Bytes framed(const Bytes &body)
{
    Bytes out;
    out.reserve(body.size() + 4);
    put32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
QByteArray array(const Bytes &bytes)
{
    return QByteArray(reinterpret_cast<const char *>(bytes.data()),
                      static_cast<qsizetype>(bytes.size()));
}
Bytes textBody(const std::wstring &text)
{
    const auto utf16 = QString::fromStdWString(text);
    Bytes out;
    out.reserve(static_cast<size_t>(utf16.size()) * 2);
    for (const auto c : utf16)
        put16(out, c.unicode());
    return out;
}
QString bodyText(const std::uint8_t *data, size_t size)
{
    QString out;
    out.reserve(static_cast<qsizetype>(size / 2));
    for (size_t i = 0; i + 1 < size; i += 2)
        out.append(QChar(get16(data + i)));
    return out;
}
QString clean(const QString &text, qsizetype most)
{
    QString out;
    out.reserve(std::min(text.size(), most));
    for (qsizetype i = 0; i < text.size() && out.size() < most; ++i)
    {
        const auto c = text[i].unicode();
        if (c < 0x20 || (c >= 0x7f && c <= 0x9f) || (c >= 0x200b && c <= 0x200f) ||
            (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0xfeff ||
            (c >= 0xfff9 && c <= 0xfffb))
        {
            if (c == '\n' || c == '\t')
                out += ' ';
            continue;
        }
        if (QChar::isHighSurrogate(c))
        {
            if (i + 1 < text.size() && text[i + 1].isLowSurrogate() && out.size() + 2 <= most)
            {
                out += text[i];
                out += text[++i];
            }
            continue;
        }
        if (QChar::isLowSurrogate(c))
            continue;
        out += text[i];
    }
    while (out.endsWith(' '))
        out.chop(1);
    return out;
}
Bytes cleanBody(const std::wstring &text, int most)
{
    return textBody(clean(QString::fromStdWString(text), most).toStdWString());
}
bool sensible(const Picture &p)
{
    for (const float value :
         {p.x, p.floorHalf, p.pixelsPerMetre, p.feetX, p.feetY, p.headX, p.headY})
        if (!std::isfinite(value))
            return false;
    if (p.width <= 0 || p.height <= 0 || p.width > PictureMost || p.height > PictureMost ||
        p.pixelsPerMetre < 20 || p.pixelsPerMetre > 4000 || p.floorHalf <= 0 || p.floorHalf > 100 ||
        std::abs(p.x) > 100)
        return false;
    const float w = static_cast<float>(p.width), h = static_cast<float>(p.height);
    return p.feetX > -w && p.feetX < 2 * w && p.feetY > -h && p.feetY < 2 * h && p.headX > -w &&
           p.headX < 2 * w && p.headY > -h && p.headY < 2 * h;
}
void putMarks(Bytes &out, const Picture &p)
{
    put32(out, p.number);
    for (float value : {p.x, p.floorHalf, p.pixelsPerMetre, p.feetX, p.feetY, p.headX, p.headY})
        put32(out, std::bit_cast<std::uint32_t>(value));
    put16(out, static_cast<std::uint16_t>(p.width));
    put16(out, static_cast<std::uint16_t>(p.height));
}
bool takeMarks(const std::uint8_t *data, size_t size, Picture &p)
{
    if (size < MarksSize)
        return false;
    p.number = get32(data);
    data += 4;
    for (float *value :
         {&p.x, &p.floorHalf, &p.pixelsPerMetre, &p.feetX, &p.feetY, &p.headX, &p.headY})
    {
        *value = std::bit_cast<float>(get32(data));
        data += 4;
    }
    p.width = get16(data);
    p.height = get16(data + 2);
    return sensible(p);
}
Bytes packPicture(const Picture &p)
{
    if (!sensible(p) || p.pixels.size() != static_cast<size_t>(p.width) * p.height * 4)
        return {};
    Bytes out;
    out.reserve(std::min<size_t>(p.pixels.size() + 64, MostFor(PictureKind)));
    putMarks(out, p);
    for (int y = 0; y < p.height; ++y)
    {
        const auto *row = p.pixels.data() + static_cast<size_t>(y) * p.width * 4;
        int x = 0;
        while (x < p.width)
        {
            int skip = 0, count = 0;
            while (x + skip < p.width && !row[(x + skip) * 4 + 3])
                ++skip;
            while (x + skip + count < p.width && row[(x + skip + count) * 4 + 3])
                ++count;
            if (out.size() + 4 + static_cast<size_t>(count) * 4 > MostFor(PictureKind))
                return {};
            put16(out, static_cast<std::uint16_t>(skip));
            put16(out, static_cast<std::uint16_t>(count));
            out.insert(out.end(), row + (x + skip) * 4, row + (x + skip + count) * 4);
            x += skip + count;
        }
    }
    return out;
}
bool unpackPicture(const std::uint8_t *data, size_t size, Picture &p)
{
    if (!takeMarks(data, size, p))
        return false;
    // Validate all runs, including the exact end, before allocating decoded pixels.
    size_t at = MarksSize;
    for (int y = 0; y < p.height; ++y)
    {
        int x = 0;
        while (x < p.width)
        {
            if (size - at < 4)
                return false;
            const int skip = get16(data + at), count = get16(data + at + 2);
            at += 4;
            if (!skip && !count)
                return false;
            if (skip + count > p.width - x || static_cast<size_t>(count) * 4 > size - at)
                return false;
            x += skip + count;
            at += static_cast<size_t>(count) * 4;
        }
    }
    if (at != size)
        return false;
    p.pixels.assign(static_cast<size_t>(p.width) * p.height * 4, 0);
    at = MarksSize;
    for (int y = 0; y < p.height; ++y)
    {
        int x = 0;
        while (x < p.width)
        {
            const int skip = get16(data + at), count = get16(data + at + 2);
            at += 4;
            x += skip;
            std::memcpy(p.pixels.data() + (static_cast<size_t>(y) * p.width + x) * 4, data + at,
                        static_cast<size_t>(count) * 4);
            at += static_cast<size_t>(count) * 4;
            x += count;
        }
    }
    for (size_t i = 0; i < p.pixels.size(); i += 4)
        for (int c = 0; c < 3; ++c)
            p.pixels[i + c] = std::min(p.pixels[i + c], p.pixels[i + 3]);
    return true;
}
struct Address
{
    QString host;
    quint16 port = Link::DefaultPort;
    bool valid = true;
};
Address splitAddress(const std::wstring &spec, bool listening)
{
    Address result;
    const QString text = QString::fromStdWString(spec).trimmed();
    QString port;
    if (text.startsWith('['))
    {
        const auto end = text.indexOf(']');
        if (end < 0)
        {
            result.valid = false;
            return result;
        }
        result.host = text.mid(1, end - 1);
        if (end + 1 < text.size())
        {
            if (text[end + 1] != ':')
            {
                result.valid = false;
                return result;
            }
            port = text.mid(end + 2);
            if (port.isEmpty())
                result.valid = false;
        }
    }
    else if (text.count(':') == 1)
    {
        result.host = text.section(':', 0, 0);
        port = text.section(':', 1);
        if (port.isEmpty())
            result.valid = false;
    }
    else if (!text.isEmpty() &&
             std::all_of(text.begin(), text.end(), [](QChar c) { return c >= '0' && c <= '9'; }))
        port = text;
    else
        result.host = text;
    if (!port.isEmpty())
    {
        bool ok = false;
        const auto number = port.toUInt(&ok);
        if (!ok || number > 65535 || (!listening && number == 0))
            result.valid = false;
        else
            result.port = static_cast<quint16>(number);
    }
    if (!listening && result.host.isEmpty())
        result.valid = false;
    return result;
}
std::wstring whereText(const QHostAddress &address, quint16 port)
{
    QString host = address.toString();
    if (address == QHostAddress::Any || address == QHostAddress::AnyIPv4 ||
        address == QHostAddress::AnyIPv6)
        host = "*";
    else if (host.contains(':'))
        host = '[' + host + ']';
    return (host + ':' + QString::number(port)).toStdWString();
}
void putName(Bytes &out, const std::wstring &name)
{
    const auto text = clean(QString::fromStdWString(name), 32);
    out.push_back(static_cast<std::uint8_t>(text.size()));
    const auto bytes = textBody(text.toStdWString());
    out.insert(out.end(), bytes.begin(), bytes.end());
}
bool getName(const std::uint8_t *data, size_t size, size_t &at, std::wstring &name)
{
    if (at >= size)
        return false;
    const auto count = data[at++];
    if (count > 32 || static_cast<size_t>(count) * 2 > size - at)
        return false;
    name = clean(bodyText(data + at, count * 2), 32).toStdWString();
    at += count * 2;
    return true;
}
QList<QHostAddress> broadcasts()
{
    QList<QHostAddress> found{QHostAddress::LocalHost, QHostAddress::Broadcast};
    for (const auto &network : QNetworkInterface::allInterfaces())
        if (network.flags().testFlag(QNetworkInterface::IsUp))
            for (const auto &entry : network.addressEntries())
                if (AtHome(entry.ip()) && entry.ip().protocol() == QAbstractSocket::IPv4Protocol &&
                    !entry.broadcast().isNull() && !found.contains(entry.broadcast()))
                    found.append(entry.broadcast());
    return found;
}
} // namespace

bool AtHome(const QHostAddress &address)
{
    bool v4 = false;
    const auto ip = address.toIPv4Address(&v4);
    if (v4)
        return (ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == (172u << 4 | 1) ||
               (ip >> 16) == (192u << 8 | 168) || (ip >> 16) == (169u << 8 | 254);
    if (address.protocol() != QAbstractSocket::IPv6Protocol)
        return false;
    if (address == QHostAddress::LocalHostIPv6)
        return true;
    const auto bytes = address.toIPv6Address();
    return (bytes[0] == 0xfe && (bytes[1] & 0xc0) == 0x80) || (bytes[0] & 0xfe) == 0xfc;
}
void Shrink(Picture &p, int maxHeight)
{
    if (maxHeight > 0 && p.height > maxHeight)
        ShrinkBy(p, static_cast<double>(maxHeight) / p.height);
}
void ShrinkBy(Picture &p, double factor)
{
    if (!std::isfinite(factor) || factor <= 0 || factor >= 1 || p.width <= 0 || p.height <= 0 ||
        p.pixels.size() != static_cast<size_t>(p.width) * p.height * 4)
        return;
    const int width = std::max(1, static_cast<int>(std::ceil(p.width * factor))),
              height = std::max(1, static_cast<int>(std::ceil(p.height * factor)));
    QImage image(p.pixels.data(), p.width, p.height, p.width * 4,
                 QImage::Format_ARGB32_Premultiplied);
    const auto scaled =
        image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    Bytes bytes(static_cast<size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y)
        std::memcpy(bytes.data() + static_cast<size_t>(y) * width * 4, scaled.constScanLine(y),
                    static_cast<size_t>(width) * 4);
    p.pixels.swap(bytes);
    p.width = width;
    p.height = height;
    const auto k = static_cast<float>(factor);
    p.feetX *= k;
    p.feetY *= k;
    p.headX *= k;
    p.headY *= k;
    p.pixelsPerMetre *= k;
}

struct Finder::Impl : QObject
{
    QUdpSocket socket;
    QTimer timer;
    QElapsedTimer elapsed;
    std::vector<Host> hosts;
    Bytes ask;
    QList<QHostAddress> targets;
    quint16 port = 0;
    int asked = 0;
    double seconds = 1.2;
    bool searching = false;
    Impl()
    {
        socket.setProxy(QNetworkProxy::NoProxy);
        QObject::connect(&socket, &QUdpSocket::readyRead, this, [this] { receive(); });
        QObject::connect(&timer, &QTimer::timeout, this, [this] { tick(); });
        timer.setInterval(25);
    }
    void tick()
    {
        const double now = elapsed.elapsed() / 1000.0;
        if (now >= seconds)
        {
            timer.stop();
            socket.close();
            searching = false;
            return;
        }
        if (asked < 3 && now >= asked * 0.3)
        {
            for (const auto &target : targets)
                socket.writeDatagram(array(ask), target, port);
            ++asked;
        }
    }
    void receive()
    {
        int budget = 64;
        while (socket.hasPendingDatagrams() && budget--)
        {
            QByteArray bytes(512, '\0');
            QHostAddress from;
            quint16 source = 0;
            const auto got = socket.readDatagram(bytes.data(), bytes.size(), &from, &source);
            if (got < 19 || !AtHome(from) || !source)
                continue;
            bytes.resize(got);
            const auto *data = reinterpret_cast<const std::uint8_t *>(bytes.constData());
            if (std::memcmp(data, FindMagic, 6) || data[6] != '!' ||
                std::memcmp(data + 7, ask.data() + 7, 8))
                continue;
            const auto tcp = get16(data + 15);
            size_t at = 17;
            Host host;
            if (!tcp || !getName(data, got, at, host.character) ||
                !getName(data, got, at, host.computer) || at != static_cast<size_t>(got))
                continue;
            host.address = whereText(from, tcp);
            bool known = false;
            for (auto &old : hosts)
            {
                if (old.address == host.address)
                {
                    known = true;
                    break;
                }
                if (old.character == host.character && old.computer == host.computer &&
                    old.address.substr(old.address.rfind(L':')) ==
                        host.address.substr(host.address.rfind(L':')))
                {
                    known = true;
                    if (old.address.rfind(L"127.", 0) == 0)
                        old.address = host.address;
                    break;
                }
            }
            if (!known && hosts.size() < 16)
                hosts.push_back(std::move(host));
        }
        if (socket.hasPendingDatagrams())
            QTimer::singleShot(0, this, [this] { receive(); });
    }
};
Finder::Finder() : impl(std::make_unique<Impl>())
{
}
Finder::~Finder() = default;
void Finder::Start(unsigned short port, double seconds)
{
    impl->timer.stop();
    impl->socket.close();
    impl->hosts.clear();
    impl->searching = false;
    if (!port || !std::isfinite(seconds) || seconds <= 0 ||
        !impl->socket.bind(QHostAddress(QHostAddress::AnyIPv4), 0))
        return;
    impl->port = port;
    impl->seconds = std::clamp(seconds, 0.05, 10.0);
    impl->targets = broadcasts();
    impl->asked = 0;
    impl->ask.assign(FindMagic, FindMagic + 6);
    impl->ask.push_back('?');
    impl->ask.resize(FindAskSize);
    if (!Crypto::Random(impl->ask.data() + 7, 8))
    {
        impl->socket.close();
        return;
    }
    impl->searching = true;
    impl->elapsed.start();
    impl->tick();
    impl->timer.start();
}
bool Finder::Searching() const
{
    return impl->searching;
}
std::vector<Host> Finder::Hosts() const
{
    return impl->hosts;
}

struct Link::Impl : QObject
{
    enum class Stage
    {
        None,
        Hello,
        Proof,
        Encrypted
    };
    QTcpServer server;
    QUdpSocket beacon;
    QPointer<QTcpSocket> socket;
    QTimer deadline, presence;
    int lookup = -1;
    std::uint64_t generation = 0;
    QList<QHostAddress> addresses;
    quint16 joinPort = 0;
    Status status = Status::Off;
    Stage stage = Stage::None;
    std::wstring problem, peerName, ownName, where;
    std::string code;
    bool listening = false, greeted = false, ownVideo = false, peerVideo = false, keyAsked = false,
         videoGap = false, ownAway = false, peerAway = false, pumpQueued = false;
    int wrongTries = 0;
    std::chrono::steady_clock::time_point heard{};
    std::unique_ptr<Crypto::KeyPair> keypair;
    std::unique_ptr<Crypto::Cipher> sealer, opener;
    Crypto::Bytes32 master{};
    Bytes hello, input, pendingPicture;
    std::deque<Bytes> pendingOther, pendingVideo;
    size_t otherBytes = 0, videoBytes = 0, receivedVideoBytes = 0, handshakeBytes = 0;
    Kind activeKind = Hello;
    bool active = false;
    std::optional<Picture> received;
    std::vector<std::wstring> chats;
    std::vector<Coded> receivedVideo;
    std::vector<Bytes> receivedGame;
    Bytes peerFace;
    int peerFaceSide = 0;
    Counts counts;
    Rate chatRate{0.5, 5}, keyRate{0.5, 2}, gameRate{20, 40}, videoRate{75, 150},
        presenceRate{3, 6}, faceRate{0.2, 3}, pictureRate{75, 150}, answerRate{20, 40};
    Impl()
    {
        server.setProxy(QNetworkProxy::NoProxy);
        beacon.setProxy(QNetworkProxy::NoProxy);
        server.setMaxPendingConnections(1);
        QObject::connect(&server, &QTcpServer::newConnection, this, [this] { accept(); });
        QObject::connect(&beacon, &QUdpSocket::readyRead, this, [this] { discover(); });
        deadline.setSingleShot(true);
        QObject::connect(&deadline, &QTimer::timeout, this,
                         [this] { finish(L"The visit handshake or connection timed out."); });
        presence.setInterval(1000);
        QObject::connect(&presence, &QTimer::timeout, this, [this] {
            if (greeted)
                enqueue(Presence, {static_cast<std::uint8_t>(ownAway ? 0 : 1)});
        });
    }
    ~Impl()
    {
        close();
    }
    void discardSocket()
    {
        if (socket)
        {
            auto *old = socket.data();
            socket = nullptr;
            QObject::disconnect(old, nullptr, this, nullptr);
            old->abort();
            old->deleteLater();
        }
    }
    void clearPeer()
    {
        greeted = false;
        peerName.clear();
        peerVideo = false;
        keyAsked = false;
        videoGap = false;
        peerAway = false;
        heard = {};
        peerFace.clear();
        peerFaceSide = 0;
        received.reset();
        chats.clear();
        receivedVideo.clear();
        receivedGame.clear();
        receivedVideoBytes = 0;
    }
    void clearChannel()
    {
        stage = Stage::None;
        input.clear();
        hello.clear();
        keypair.reset();
        sealer.reset();
        opener.reset();
        master = {};
        pendingPicture.clear();
        pendingOther.clear();
        pendingVideo.clear();
        otherBytes = videoBytes = handshakeBytes = 0;
        active = false;
        pumpQueued = false;
        chatRate = {0.5, 5};
        keyRate = {0.5, 2};
        gameRate = {20, 40};
        videoRate = {75, 150};
        presenceRate = {3, 6};
        faceRate = {0.2, 3};
        pictureRate = {75, 150};
    }
    void close()
    {
        ++generation;
        if (lookup >= 0)
        {
            QHostInfo::abortHostLookup(lookup);
            lookup = -1;
        }
        deadline.stop();
        presence.stop();
        discardSocket();
        server.close();
        beacon.close();
        addresses.clear();
        clearChannel();
        clearPeer();
        status = Status::Off;
        listening = false;
    }
    void finish(const std::wstring &why)
    {
        const bool visited = greeted;
        deadline.stop();
        presence.stop();
        discardSocket();
        clearChannel();
        if (listening && server.isListening() && !visited && wrongTries < 5)
        {
            clearPeer();
            status = Status::Listening;
            return;
        }
        server.close();
        beacon.close();
        status = Status::Closed;
        problem = wrongTries >= 5 ? L"Too many incorrect visit proofs; stopped waiting." : why;
        peerAway = true;
        heard = {};
    }
    void attach(QTcpSocket *connected)
    {
        socket = connected;
        connected->setParent(this);
        connected->setReadBufferSize(65536);
        connected->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        QObject::connect(connected, &QTcpSocket::readyRead, this, [this, connected] {
            if (socket == connected)
                read();
        });
        QObject::connect(connected, &QTcpSocket::bytesWritten, this,
                         [this, connected](qint64 bytes) {
                             if (socket != connected)
                                 return;
                             const auto handshake = std::min<size_t>(handshakeBytes, bytes);
                             handshakeBytes -= handshake;
                             counts.sentBytes += static_cast<std::uint64_t>(bytes - handshake);
                             if (!connected->bytesToWrite())
                             {
                                 if (active && activeKind == PictureKind)
                                     ++counts.sentPictures;
                                 active = false;
                                 schedule();
                             }
                         });
        QObject::connect(connected, &QTcpSocket::disconnected, this, [this, connected] {
            if (socket == connected)
                finish(L"The other side left.");
        });
        QObject::connect(connected, &QTcpSocket::errorOccurred, this,
                         [this, connected](QAbstractSocket::SocketError) {
                             if (socket != connected)
                                 return;
                             if (stage == Stage::None && !listening && !addresses.isEmpty())
                             {
                                 discardSocket();
                                 connectNext();
                             }
                             else
                                 finish(connected->errorString().toStdWString());
                         });
    }
    void accept()
    {
        while (server.hasPendingConnections())
        {
            auto *peer = server.nextPendingConnection();
            if (socket || status != Status::Listening || !AtHome(peer->peerAddress()))
            {
                peer->abort();
                peer->deleteLater();
                continue;
            }
            clearChannel();
            clearPeer();
            attach(peer);
            begin();
        }
    }
    void connectNext()
    {
        if (addresses.isEmpty())
        {
            finish(L"Could not connect to the LAN address.");
            return;
        }
        auto *next = new QTcpSocket(this);
        next->setProxy(QNetworkProxy::NoProxy);
        attach(next);
        const auto address = addresses.takeFirst();
        QObject::connect(next, &QTcpSocket::connected, this, [this, next] {
            if (socket != next)
                return;
            if (!AtHome(next->peerAddress()))
            {
                finish(L"The peer is outside the local network.");
                return;
            }
            begin();
        });
        next->connectToHost(address, joinPort);
    }
    void writeHandshake(const Bytes &body)
    {
        if (!socket)
            return;
        const auto bytes = framed(body);
        handshakeBytes += bytes.size();
        socket->write(array(bytes));
    }
    void begin()
    {
        if (!socket || !AtHome(socket->peerAddress()))
        {
            finish(L"The peer is outside the local network.");
            return;
        }
        keypair = std::make_unique<Crypto::KeyPair>();
        if (!keypair->Make())
        {
            finish(L"Could not make the visit keys.");
            return;
        }
        hello.assign(Magic, Magic + 6);
        hello.insert(hello.end(), keypair->Public().begin(), keypair->Public().end());
        hello.resize(HelloSize);
        if (!Crypto::Random(hello.data() + 70, 16))
        {
            finish(L"Could not make the visit nonce.");
            return;
        }
        stage = Stage::Hello;
        deadline.start(10000);
        writeHandshake(hello);
        if (socket->bytesAvailable())
            read();
    }
    bool handshake(const Bytes &theirs)
    {
        if (stage == Stage::Hello)
        {
            if (std::memcmp(theirs.data(), Magic, 6))
                return false;
            Crypto::PublicKey publicKey{};
            std::copy(theirs.begin() + 6, theirs.begin() + 70, publicKey.begin());
            Crypto::Bytes32 shared{};
            if (!keypair->Agree(publicKey, shared))
                return false;
            const auto &first = listening ? hello : theirs;
            const auto &second = listening ? theirs : hello;
            static constexpr char label[] = "MikuMikuDesktopPerch visit keys v6";
            master = Crypto::Hmac(shared, {{label, sizeof(label) - 1},
                                           {code.data(), code.size()},
                                           {first.data(), first.size()},
                                           {second.data(), second.size()}});
            keypair.reset();
            stage = Stage::Proof;
            if (!listening)
            {
                const auto proof = Crypto::Hmac(master, {{"joiner proves the code", 22}});
                writeHandshake(Bytes(proof.begin(), proof.end()));
            }
            return true;
        }
        const auto proof = Crypto::Hmac(
            master, {{listening ? "joiner proves the code" : "waiter proves the code", 22}});
        if (!Crypto::Same(theirs.data(), proof.data(), proof.size()))
        {
            if (listening)
                ++wrongTries;
            return false;
        }
        if (listening)
        {
            const auto reply = Crypto::Hmac(master, {{"waiter proves the code", 22}});
            writeHandshake(Bytes(reply.begin(), reply.end()));
        }
        const auto toJoiner = Crypto::Hmac(master, {{"waiter to joiner", 16}}),
                   toWaiter = Crypto::Hmac(master, {{"joiner to waiter", 16}});
        sealer = std::make_unique<Crypto::Cipher>();
        opener = std::make_unique<Crypto::Cipher>();
        if (!sealer->Set(listening ? toJoiner : toWaiter) ||
            !opener->Set(listening ? toWaiter : toJoiner))
            return false;
        master = {};
        stage = Stage::Encrypted;
        Bytes greeting{static_cast<std::uint8_t>(ownVideo ? 1 : 0)};
        const auto name = cleanBody(ownName, 24);
        greeting.insert(greeting.end(), name.begin(), name.end());
        enqueue(Hello, std::move(greeting));
        return true;
    }
    void read()
    {
        if (!socket)
            return;
        const auto capacity = Largest + 4 - input.size();
        if (!capacity)
        {
            finish(L"The incoming visit data is too large.");
            return;
        }
        const auto bytes = socket->read(static_cast<qint64>(std::min<size_t>(capacity, 65536)));
        if (stage == Stage::Encrypted)
            counts.receivedBytes += bytes.size();
        input.insert(input.end(), reinterpret_cast<const std::uint8_t *>(bytes.constData()),
                     reinterpret_cast<const std::uint8_t *>(bytes.constData()) + bytes.size());
        parse();
        // A TCP read may contain the end of a maximum-size frame plus the next one.
        // Parse the complete frame before admitting more bytes into the bounded buffer.
        if (socket && socket->bytesAvailable())
        {
            const auto current = socket;
            const auto run = generation;
            QTimer::singleShot(0, this, [this, current, run] {
                if (generation == run && socket == current)
                    read();
            });
        }
    }
    void parse()
    {
        size_t at = 0;
        int budget = 32;
        while (socket && input.size() - at >= 4 && budget--)
        {
            const auto length = get32(input.data() + at);
            const bool encrypted = stage == Stage::Encrypted;
            const size_t expected = stage == Stage::Hello ? HelloSize : 32;
            if ((encrypted && (length <= Crypto::Cipher::Tag || length > Largest)) ||
                (!encrypted && length != expected))
            {
                finish(L"The other side sent an invalid visit frame length.");
                return;
            }
            if (input.size() - at - 4 < length)
                break;
            Bytes message(input.begin() + static_cast<std::ptrdiff_t>(at + 4),
                          input.begin() + static_cast<std::ptrdiff_t>(at + 4 + length));
            at += 4 + length;
            if (!encrypted)
            {
                if (!handshake(message))
                {
                    finish(L"The visit protocol or pairing code did not match.");
                    return;
                }
            }
            else
            {
                Bytes opened;
                if (!opener->Open(message.data(), message.size(), opened) || opened.empty())
                {
                    finish(L"The visit data was damaged or tampered with.");
                    return;
                }
                const auto kind = opened[0];
                if (kind < Hello || kind > Face || opened.size() - 1 > MostFor(kind) ||
                    (!greeted && kind != Hello) ||
                    !handle(kind, opened.data() + 1, opened.size() - 1))
                {
                    finish(L"The other side sent invalid visit data.");
                    return;
                }
            }
        }
        if (at)
            input.erase(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(at));
        if (budget < 0 && input.size() >= 4)
            QTimer::singleShot(0, this, [this] {
                if (socket)
                    parse();
            });
    }
    bool handle(std::uint8_t kind, const std::uint8_t *data, size_t size)
    {
        switch (kind)
        {
        case Hello: {
            if (greeted || !size || (size - 1) % 2 || data[0] > 1)
                return false;
            peerVideo = data[0] & 1;
            peerName = clean(bodyText(data + 1, size - 1), 24).toStdWString();
            if (peerName.empty())
                peerName = L"The other";
            greeted = true;
            status = Status::Connected;
            deadline.stop();
            presence.start();
            enqueue(Presence, {static_cast<std::uint8_t>(ownAway ? 0 : 1)});
            return true;
        }
        case PictureKind: {
            if (!pictureRate.take())
                return true;
            Picture p;
            if (!unpackPicture(data, size, p))
                return false;
            received = std::move(p);
            ++counts.receivedPictures;
            return true;
        }
        case Chat: {
            if (size % 2)
                return false;
            const auto line = clean(bodyText(data, size), 200);
            if (!line.isEmpty() && chatRate.take() && chats.size() < 20)
                chats.push_back(line.toStdWString());
            return true;
        }
        case Game:
            if (!size || !gameRate.take() || receivedGame.size() >= 64)
                return false;
            receivedGame.emplace_back(data, data + size);
            return true;
        case Presence:
            if (size != 1 || data[0] > 1)
                return false;
            if (presenceRate.take())
            {
                peerAway = !data[0];
                heard = std::chrono::steady_clock::now();
            }
            return true;
        case KeyPlease:
            if (size)
                return false;
            if (keyRate.take())
                keyAsked = true;
            return true;
        case Face: {
            if (size < 2)
                return false;
            const int side = get16(data);
            if (side < 16 || side > FaceMost || size != 2 + static_cast<size_t>(side) * side * 4 ||
                !faceRate.take())
                return false;
            peerFace.assign(data + 2, data + size);
            for (size_t i = 0; i < peerFace.size(); i += 4)
                for (int c = 0; c < 3; ++c)
                    peerFace[i + c] = std::min(peerFace[i + c], peerFace[i + 3]);
            peerFaceSide = side;
            return true;
        }
        case Video: {
            Coded c;
            if (!takeMarks(data, size, c.marks) || size <= MarksSize ||
                c.marks.width != VideoFrame::Width || c.marks.height != VideoFrame::Height ||
                !VideoLooksRight(data + MarksSize, size - MarksSize))
                return false;
            ++counts.receivedVideo;
            counts.videoBytes += size;
            if (!videoRate.take() || receivedVideo.size() >= 120 ||
                receivedVideoBytes + size > VideoBytesMost)
            {
                receivedVideo.clear();
                receivedVideoBytes = 0;
                videoGap = true;
                return true;
            }
            c.bytes.assign(data + MarksSize, data + size);
            receivedVideoBytes += size;
            receivedVideo.push_back(std::move(c));
            return true;
        }
        default:
            return false;
        }
    }
    bool enqueue(Kind kind, Bytes body)
    {
        if (body.size() > MostFor(kind) || pendingOther.size() >= 64 ||
            otherBytes + body.size() + 1 > OtherBytesMost)
            return false;
        body.insert(body.begin(), kind);
        otherBytes += body.size();
        pendingOther.push_back(std::move(body));
        schedule();
        return true;
    }
    void schedule()
    {
        if (pumpQueued)
            return;
        pumpQueued = true;
        const auto current = generation;
        QTimer::singleShot(0, this, [this, current] {
            if (current != generation)
                return;
            pumpQueued = false;
            pump();
        });
    }
    void pump()
    {
        if (!socket || stage != Stage::Encrypted || socket->bytesToWrite())
            return;
        Bytes body;
        if (!pendingOther.empty())
        {
            body = std::move(pendingOther.front());
            pendingOther.pop_front();
            otherBytes -= body.size();
        }
        else if (!pendingVideo.empty())
        {
            body = std::move(pendingVideo.front());
            pendingVideo.pop_front();
            videoBytes -= body.size();
            ++counts.sentVideo;
        }
        else if (!pendingPicture.empty())
            body.swap(pendingPicture);
        else
            return;
        activeKind = static_cast<Kind>(body[0]);
        active = true;
        Bytes sealed;
        if (!sealer->Seal(body.data(), body.size(), sealed))
        {
            finish(L"Could not seal visit data.");
            return;
        }
        const auto bytes = framed(sealed);
        if (socket->write(array(bytes)) != static_cast<qint64>(bytes.size()))
            finish(L"Could not send visit data.");
    }
    void discover()
    {
        int budget = 64;
        while (beacon.hasPendingDatagrams() && budget--)
        {
            std::uint8_t data[64]{};
            QHostAddress from;
            quint16 port = 0;
            const auto size =
                beacon.readDatagram(reinterpret_cast<char *>(data), sizeof(data), &from, &port);
            if (size != FindAskSize || socket || status != Status::Listening || !AtHome(from) ||
                !port || std::memcmp(data, FindMagic, 6) || data[6] != '?' || !answerRate.take())
                continue;
            Bytes answer(FindMagic, FindMagic + 6);
            answer.push_back('!');
            answer.insert(answer.end(), data + 7, data + 15);
            put16(answer, server.serverPort());
            putName(answer, ownName);
            putName(answer, QHostInfo::localHostName().toStdWString());
            beacon.writeDatagram(array(answer), from, port);
        }
        if (beacon.hasPendingDatagrams())
            QTimer::singleShot(0, this, [this] { discover(); });
    }
};
Link::Link() : impl(std::make_unique<Impl>())
{
}
Link::~Link() = default;
std::wstring Link::NormalCode(const std::wstring &text)
{
    std::wstring out;
    for (wchar_t c : text)
    {
        if (c >= L'a' && c <= L'z')
            c = c - L'a' + L'A';
        if (c >= 0xff10 && c <= 0xff19)
            c = c - 0xff10 + L'0';
        if (c >= 0xff21 && c <= 0xff3a)
            c = c - 0xff21 + L'A';
        if (c >= 0xff41 && c <= 0xff5a)
            c = c - 0xff41 + L'A';
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9'))
            out += c;
    }
    return out.size() >= 6 && out.size() <= 16 ? out : std::wstring();
}
bool Link::Listen(const std::wstring &spec, const std::wstring &given, const std::wstring &name,
                  std::wstring &error)
{
    impl->close();
    error.clear();
    const auto address = splitAddress(spec, true);
    QHostAddress bind = QHostAddress::AnyIPv4;
    if (!address.valid ||
        (!address.host.isEmpty() && address.host != "*" &&
         (!bind.setAddress(address.host) ||
          (!AtHome(bind) && bind != QHostAddress::AnyIPv4 && bind != QHostAddress::AnyIPv6))))
    {
        error = L"Could not read a local address to listen on.";
        return false;
    }
    if (!impl->server.listen(bind, address.port))
    {
        error = impl->server.errorString().toStdWString();
        return false;
    }
    impl->beacon.bind(bind, impl->server.serverPort());
    impl->ownName = name;
    impl->where = whereText(bind, impl->server.serverPort());
    const auto code = NormalCode(given);
    const auto chosen = code.empty() ? std::wstring(HomeCode) : code;
    impl->code.assign(chosen.begin(), chosen.end());
    impl->wrongTries = 0;
    impl->counts = {};
    impl->problem.clear();
    impl->listening = true;
    impl->status = Status::Listening;
    return true;
}
bool Link::Join(const std::wstring &spec, const std::wstring &given, const std::wstring &name,
                std::wstring &error)
{
    impl->close();
    error.clear();
    const auto address = splitAddress(spec, false);
    if (!address.valid)
    {
        error = L"Enter a host address and a valid port.";
        return false;
    }
    QHostAddress numeric;
    if (numeric.setAddress(address.host) && !AtHome(numeric))
    {
        error = L"Visiting is only allowed within the local network.";
        return false;
    }
    impl->ownName = name;
    impl->where = numeric.isNull()
                      ? (address.host + ':' + QString::number(address.port)).toStdWString()
                      : whereText(numeric, address.port);
    const auto normal = NormalCode(given);
    const auto chosen = normal.empty() ? std::wstring(HomeCode) : normal;
    impl->code.assign(chosen.begin(), chosen.end());
    impl->wrongTries = 0;
    impl->counts = {};
    impl->problem.clear();
    impl->joinPort = address.port;
    impl->status = Status::Connecting;
    impl->deadline.start(8000);
    if (!numeric.isNull())
    {
        impl->addresses = {numeric};
        impl->connectNext();
    }
    else
    {
        const auto generation = impl->generation;
        auto *state = impl.get();
        state->lookup =
            QHostInfo::lookupHost(address.host, state, [state, generation](const QHostInfo &found) {
                if (state->generation != generation)
                    return;
                state->lookup = -1;
                for (const auto &candidate : found.addresses())
                    if (AtHome(candidate) && !state->addresses.contains(candidate))
                        state->addresses.append(candidate);
                if (state->addresses.isEmpty())
                {
                    state->finish(L"No local-network address was found for this host.");
                    return;
                }
                state->connectNext();
            });
    }
    return true;
}
void Link::Close()
{
    impl->close();
}
Status Link::State() const
{
    return impl->status;
}
std::wstring Link::Code() const
{
    std::wstring shown(impl->code.begin(), impl->code.end());
    if (shown.size() == 8)
        shown.insert(4, L"-");
    return shown;
}
std::wstring Link::Problem() const
{
    return impl->problem;
}
std::wstring Link::PeerName() const
{
    return impl->peerName;
}
std::wstring Link::Where() const
{
    return impl->where;
}
Link::Counts Link::Totals() const
{
    return impl->counts;
}
void Link::SendPicture(const Picture &picture)
{
    if (impl->status != Status::Connected)
        return;
    auto body = packPicture(picture);
    if (body.empty())
        return;
    body.insert(body.begin(), PictureKind);
    if (!impl->pendingPicture.empty())
        ++impl->counts.droppedPictures;
    impl->pendingPicture = std::move(body);
    impl->schedule();
}
void Link::SendChat(const std::wstring &text)
{
    if (impl->status != Status::Connected)
        return;
    auto body = cleanBody(text, 200);
    if (!body.empty())
        impl->enqueue(Chat, std::move(body));
}
bool Link::TakePicture(Picture &picture)
{
    if (!impl->received)
        return false;
    picture = std::move(*impl->received);
    impl->received.reset();
    return true;
}
std::vector<std::wstring> Link::TakeChats()
{
    std::vector<std::wstring> out;
    out.swap(impl->chats);
    return out;
}
void Link::SetVideo(bool value)
{
    impl->ownVideo = value;
}
bool Link::PeerVideo() const
{
    return impl->peerVideo;
}
void Link::SendVideo(const Picture &marks, const Bytes &coded)
{
    if (impl->status != Status::Connected || !impl->peerVideo || !sensible(marks) ||
        marks.width != VideoFrame::Width || marks.height != VideoFrame::Height ||
        coded.size() + MarksSize > MostFor(Video) || !VideoLooksRight(coded.data(), coded.size()))
        return;
    if (impl->pendingVideo.size() >= 120 ||
        impl->videoBytes + coded.size() + MarksSize + 1 > VideoBytesMost)
    {
        impl->videoGap = true;
        impl->keyAsked = true;
        return;
    }
    Bytes body{Video};
    putMarks(body, marks);
    body.insert(body.end(), coded.begin(), coded.end());
    impl->videoBytes += body.size();
    impl->pendingVideo.push_back(std::move(body));
    impl->schedule();
}
std::vector<Link::Coded> Link::TakeVideo()
{
    std::vector<Coded> out;
    out.swap(impl->receivedVideo);
    impl->receivedVideoBytes = 0;
    return out;
}
size_t Link::VideoBacklog() const
{
    return impl->videoBytes +
           (impl->socket ? static_cast<size_t>(impl->socket->bytesToWrite()) : 0);
}
void Link::AskForKey()
{
    if (impl->status == Status::Connected && impl->enqueue(KeyPlease, {}))
        ++impl->counts.keysAsked;
}
bool Link::TakeKeyRequest()
{
    return std::exchange(impl->keyAsked, false);
}
bool Link::TakeVideoGap()
{
    return std::exchange(impl->videoGap, false);
}
void Link::SetAway(bool value)
{
    impl->ownAway = value;
}
bool Link::PeerHere() const
{
    return !impl->peerAway && impl->heard.time_since_epoch().count() != 0 &&
           std::chrono::steady_clock::now() - impl->heard < std::chrono::seconds(3);
}
void Link::SendFace(const Bytes &pixels, int side)
{
    if (impl->status != Status::Connected || side < 16 || side > FaceMost ||
        pixels.size() != static_cast<size_t>(side) * side * 4)
        return;
    Bytes body;
    put16(body, static_cast<std::uint16_t>(side));
    body.insert(body.end(), pixels.begin(), pixels.end());
    impl->enqueue(Face, std::move(body));
}
bool Link::PeerFace(Bytes &pixels, int &side) const
{
    if (!impl->peerFaceSide)
        return false;
    pixels = impl->peerFace;
    side = impl->peerFaceSide;
    return true;
}
void Link::SendGame(const Bytes &body)
{
    if (impl->status == Status::Connected && !body.empty() && body.size() <= 48)
        impl->enqueue(Game, body);
}
std::vector<Bytes> Link::TakeGame()
{
    std::vector<Bytes> out;
    out.swap(impl->receivedGame);
    return out;
}
} // namespace MikuMikuDesktopPerch::Visit
