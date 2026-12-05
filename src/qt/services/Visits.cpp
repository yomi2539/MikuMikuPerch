// SPDX-License-Identifier: GPL-3.0-only
#include "Visits.hpp"
#include "../DesktopPet.hpp"
#include "../games/VisitGames.h"
#include "../visit/VisitVideo.hpp"
#include "ConversationBubble.hpp"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <optional>
#include <utility>

namespace mmp::qtapp
{
namespace
{
namespace wire = MikuMikuDesktopPerch::Visit;

class Guest final : public QWidget
{
  public:
    explicit Guest(QWidget *parent)
        : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                              Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput)
    {
        setObjectName("visitGuest");
        if (QGuiApplication::platformName().startsWith("wayland"))
        {
            setWindowTitle("MikuMikuPerch · guest " + QUuid::createUuid().toString(QUuid::Id128));
            placement = WindowSurfaces::create(windowTitle());
        }
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void picture(const wire::Picture &p, const QRect &area, double pixelsPerMetre)
    {
        const double ratio = pixelsPerMetre / p.pixelsPerMetre;
        const QPointF feet(area.x() + area.width() * .5 + p.x * pixelsPerMetre, area.bottom() + 1);
        const QPointF origin = feet - QPointF(p.feetX, p.feetY) * ratio;
        const auto size =
            QSize(std::max(1, qCeil(p.width * ratio)), std::max(1, qCeil(p.height * ratio)));
        // Retain the fraction of a pixel in the paint transform instead of rounding the feet.
        const QPoint integer(qFloor(origin.x()), qFloor(origin.y()));
        const auto visible = QRect(integer, size + QSize(2, 2)).intersected(area);
        if (visible.isEmpty())
        {
            hide();
            return;
        }
        fraction = origin - visible.topLeft();
        const QImage borrowed(p.pixels.data(), p.width, p.height, p.width * 4,
                              QImage::Format_ARGB32_Premultiplied);
        image = borrowed.copy();
        scale = ratio;
        head = (origin + QPointF(p.headX, p.headY) * ratio).toPoint();
        setGeometry(visible);
        setProperty("visitFeet", feet);
        update();
        show();
        if (placement)
            placement->setNativePosition(visible.topLeft(), true, false);
    }
    QPoint speechHead() const
    {
        return head;
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(fraction);
        painter.scale(scale, scale);
        painter.drawImage(QPoint(), image);
    }

  private:
    QImage image;
    QPointF fraction;
    QPoint head;
    double scale = 1;
    std::unique_ptr<WindowSurfaces> placement;
};

QImage fromPixels(const std::vector<std::uint8_t> &pixels, int width, int height)
{
    if (width <= 0 || height <= 0 || pixels.size() != size_t(width) * height * 4)
        return {};
    return QImage(pixels.data(), width, height, width * 4, QImage::Format_ARGB32_Premultiplied)
        .copy();
}

wire::Picture pictureOf(const DesktopPet::VisitFrame &frame, const QRect &area,
                        std::uint32_t number)
{
    wire::Picture p;
    p.width = frame.image.width();
    p.height = frame.image.height();
    p.pixels.resize(size_t(p.width) * p.height * 4);
    for (int row = 0; row < p.height; ++row)
        std::memcpy(p.pixels.data() + size_t(row) * p.width * 4, frame.image.constScanLine(row),
                    size_t(p.width) * 4);
    const double horizontal = double(p.width) / std::max(1, frame.geometry.width());
    const double vertical = double(p.height) / std::max(1, frame.geometry.height());
    p.feetX = float(frame.feet.x() * horizontal);
    p.feetY = float(frame.feet.y() * vertical);
    p.headX = float(frame.head.x() * horizontal);
    p.headY = float(frame.head.y() * vertical);
    p.pixelsPerMetre = float(std::clamp(frame.pixelsPerMetre * vertical, 20., 4000.));
    p.x = float((frame.geometry.x() + frame.feet.x() - area.x() - area.width() * .5) /
                frame.pixelsPerMetre);
    p.floorHalf = float(area.width() * .5 / frame.pixelsPerMetre);
    p.number = number;
    // Fixed for a given desktop size, independent of the changing visible silhouette.
    wire::ShrinkBy(p, std::min(1., 480. / std::max(1, p.height)));
    return p;
}

wire::VideoFrame videoOf(const wire::Picture &picture, wire::Picture &marks)
{
    constexpr int width = wire::VideoFrame::Width, height = wire::VideoFrame::Height;
    const auto source = fromPixels(picture.pixels, picture.width, picture.height);
    QImage canvas(width, height, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    const int dx =
        std::clamp(qRound(width * .5 - picture.feetX), 0, std::max(0, width - picture.width));
    const int dy =
        std::clamp(qRound(height - 16 - picture.feetY), 0, std::max(0, height - picture.height));
    QPainter painter(&canvas);
    painter.drawImage(dx, dy, source);
    painter.end();
    marks = picture;
    marks.pixels.clear();
    marks.width = width;
    marks.height = height;
    marks.feetX += dx;
    marks.feetY += dy;
    marks.headX += dx;
    marks.headY += dy;
    wire::VideoFrame frame;
    frame.pixels.assign(canvas.constBits(), canvas.constBits() + canvas.sizeInBytes());
    return frame;
}
} // namespace

struct Visits::Impl
{
    struct Actor
    {
        QPointer<DesktopPet> pet;
        QPointer<QMenu> menu;
        QString name;
        std::function<void(const QString &)> announce;
    };
    explicit Impl(Visits &owner) : owner(owner), games(&owner)
    {
        owner.setObjectName("desktopVisits");
        games.send = [this](const QByteArray &bytes) {
            link.SendGame(std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
        };
        games.notify = [this](const QString &text) { tell(text); };
        clock.start();
        QObject::connect(&timer, &QTimer::timeout, &owner, [this] { tick(); });
        timer.start(33);
    }
    ~Impl()
    {
        stop();
    }
    Visits &owner;
    wire::Link link;
    wire::Finder finder;
    VisitGames games;
    QList<Actor> actors;
    QPointer<DesktopPet> selected;
    DesktopPet *selectedIdentity = nullptr;
    std::unique_ptr<Guest> guest;
    std::unique_ptr<ConversationBubble> bubble;
    std::unique_ptr<WindowSurfaces> bubblePlacement;
    QPointer<QDialog> discovery;
    QTimer timer;
    QElapsedTimer clock;
    wire::Status told = wire::Status::Off;
    std::optional<wire::Picture> lastPicture;
    wire::VideoEncoder encoder;
    wire::VideoDecoder decoder;
    std::deque<wire::Picture> encodingMarks, decodingMarks;
    bool enabled = true, video = false, keyNext = true;
    double sendAt = 0, bubbleUntil = 0, lastFace = 0;
    std::uint32_t number = 0;
    QImage ownFace, peerFace;

    Actor *actor(DesktopPet *pet)
    {
        const auto found = std::find_if(actors.begin(), actors.end(),
                                        [pet](const Actor &a) { return a.pet == pet; });
        return found == actors.end() ? nullptr : &*found;
    }
    void tell(const QString &text)
    {
        if (auto *a = actor(selected); a && a->announce)
            a->announce(text);
    }
    QRect area() const
    {
        if (!selected)
            return {};
        auto *screen = QGuiApplication::screenAt(selected->confirmedGeometry().center());
        return (screen ? screen : selected->screen())->availableGeometry();
    }
    void stop()
    {
        games.setConnected(false);
        games.close();
        link.Close();
        if (discovery)
        {
            discovery->close();
            discovery->deleteLater();
            discovery.clear();
        }
        if (selected)
            selected->setVisiting(false);
        // Bubble is also a QObject child of the guest; release it before its parent.
        bubblePlacement.reset();
        bubble.reset();
        guest.reset();
        lastPicture.reset();
        selected.clear();
        selectedIdentity = nullptr;
        encodingMarks.clear();
        decodingMarks.clear();
        video = false;
        told = wire::Status::Off;
        ownFace = {};
        peerFace = {};
        bubbleUntil = 0;
        updateMenus();
    }
    void updateMenus()
    {
        const auto status = link.State();
        const bool connected = status == wire::Status::Connected;
        const bool busy =
            status == wire::Status::Listening || status == wire::Status::Connecting || connected;
        for (auto &a : actors)
            if (a.menu)
            {
                a.menu->menuAction()->setVisible(enabled);
                if (auto *item = a.menu->findChild<QAction *>("visitListen"))
                    item->setEnabled(enabled && !busy);
                if (auto *item = a.menu->findChild<QAction *>("visitFind"))
                    item->setEnabled(enabled && !busy);
                if (auto *item = a.menu->findChild<QAction *>("visitAddress"))
                    item->setEnabled(enabled && !busy);
                if (auto *item = a.menu->findChild<QAction *>("visitStop"))
                    item->setEnabled(busy || status == wire::Status::Closed);
                if (auto *item = a.menu->findChild<QAction *>("visitSay"))
                    item->setEnabled(connected);
                if (auto *item = a.menu->findChild<QMenu *>("visitGestures"))
                    item->setEnabled(connected && a.pet == selected);
                if (auto *item = a.menu->findChild<QMenu *>("visitGameMenu"))
                    item->setEnabled(connected);
            }
    }
    bool start(DesktopPet &pet, const QString &address, bool waiting, QString *error)
    {
        if (!enabled)
        {
            if (error)
                *error = QObject::tr("访问已在桌宠设置中关闭。");
            return false;
        }
        auto *a = actor(&pet);
        if (!a)
        {
            if (error)
                *error = QObject::tr("这个角色未绑定访问服务。");
            return false;
        }
        const auto name = a->name;
        stop();
        selected = &pet;
        selectedIdentity = &pet;
        link.SetVideo(wire::VideoAvailable());
        std::wstring why;
        const bool ok = waiting ? link.Listen(address.toStdWString(), {}, name.toStdWString(), why)
                                : link.Join(address.toStdWString(), {}, name.toStdWString(), why);
        if (!ok)
        {
            selected.clear();
            selectedIdentity = nullptr;
            if (error)
                *error = QString::fromStdWString(why);
            updateMenus();
            return false;
        }
        pet.setVisiting(true);
        guest = std::make_unique<Guest>(&pet);
        bubble = std::make_unique<ConversationBubble>(guest.get());
        bubble->setObjectName("visitSpeechBubble");
        if (QGuiApplication::platformName().startsWith("wayland"))
        {
            bubble->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                   Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
            bubble->setWindowTitle("MikuMikuPerch · visitor speech " +
                                   QUuid::createUuid().toString(QUuid::Id128));
            bubblePlacement = WindowSurfaces::create(bubble->windowTitle());
        }
        number = 0;
        sendAt = 0;
        lastFace = 0;
        keyNext = true;
        told = wire::Status::Off;
        tell(waiting ? QObject::tr("正在 %1 等待同一网络中的访客。")
                           .arg(QString::fromStdWString(link.Where()))
                     : QObject::tr("正在连接 %1…").arg(address));
        updateMenus();
        return true;
    }
    void showAddress(DesktopPet &pet)
    {
        bool accepted = false;
        const auto address = QInputDialog::getText(
            &pet, QObject::tr("去访问"), QObject::tr("对方的局域网地址（例如 192.168.1.10）"),
            QLineEdit::Normal, {}, &accepted);
        if (!accepted || address.trimmed().isEmpty())
            return;
        QString error;
        if (!start(pet, address.trimmed(), false, &error))
            QMessageBox::warning(&pet, QObject::tr("访问"), error);
    }
    void find(DesktopPet &pet)
    {
        if (discovery)
        {
            discovery->raise();
            return;
        }
        finder.Start(wire::Link::DefaultPort);
        auto *dialog = new QDialog(&pet);
        discovery = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("visitDiscovery");
        dialog->setWindowTitle(QObject::tr("选择同一网络中的角色"));
        auto *layout = new QVBoxLayout(dialog);
        auto *label = new QLabel(QObject::tr("正在寻找等待访问的角色…"));
        layout->addWidget(label);
        auto *list = new QListWidget;
        list->setObjectName("visitHosts");
        layout->addWidget(list);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        QObject::connect(list, &QListWidget::currentRowChanged, dialog, [buttons](int row) {
            buttons->button(QDialogButtonBox::Ok)->setEnabled(row >= 0);
        });
        QPointer<DesktopPet> target = &pet;
        auto join = [this, dialog, list, target] {
            auto *item = list->currentItem();
            if (!item || !target)
                return;
            const auto address = item->data(Qt::UserRole).toString();
            dialog->accept();
            QString error;
            if (!start(*target, address, false, &error))
                QMessageBox::warning(target, QObject::tr("访问"), error);
        };
        QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, join);
        QObject::connect(list, &QListWidget::itemDoubleClicked, dialog,
                         [join](QListWidgetItem *) { join(); });
        auto *poll = new QTimer(dialog);
        QObject::connect(poll, &QTimer::timeout, dialog, [this, poll, list, label] {
            if (finder.Searching())
                return;
            poll->stop();
            const auto hosts = finder.Hosts();
            for (const auto &host : hosts)
            {
                auto *item = new QListWidgetItem(QString::fromStdWString(host.character) + " · " +
                                                     QString::fromStdWString(host.computer) +
                                                     " · " + QString::fromStdWString(host.address),
                                                 list);
                item->setData(Qt::UserRole, QString::fromStdWString(host.address));
            }
            label->setText(hosts.empty()
                               ? QObject::tr("没有找到等待中的角色。可关闭此窗口后通过地址访问。")
                               : QObject::tr("选择一个角色去访问。"));
            if (list->count())
                list->setCurrentRow(0);
        });
        poll->start(50);
        dialog->resize(560, 280);
        dialog->show();
    }
    void say()
    {
        if (!selected || link.State() != wire::Status::Connected)
            return;
        bool accepted = false;
        const auto text = QInputDialog::getText(selected, QObject::tr("和访客说话"),
                                                QObject::tr("让你的角色在对方桌面上说："),
                                                QLineEdit::Normal, {}, &accepted);
        if (accepted && !text.trimmed().isEmpty())
        {
            link.SendChat(text.toStdWString());
            tell(text);
        }
    }
    void bind(DesktopPet &pet, const QString &name, std::function<void(const QString &)> announce)
    {
        if (auto *a = actor(&pet))
        {
            a->name = name;
            a->announce = std::move(announce);
            return;
        }
        auto *menu = pet.actionsMenu()->addMenu(QObject::tr("访问（同一网络）"));
        menu->setObjectName("visitMenu");
        actors.push_back({&pet, menu, name, std::move(announce)});
        menu->addAction(QObject::tr("等待访客"), &owner,
                        [this, &pet] {
                            QString error;
                            if (!start(pet, QString::number(wire::Link::DefaultPort), true, &error))
                                QMessageBox::warning(&pet, QObject::tr("访问"), error);
                        })
            ->setObjectName("visitListen");
        menu->addAction(QObject::tr("选择角色去访问…"), &owner, [this, &pet] { find(pet); })
            ->setObjectName("visitFind");
        menu->addAction(QObject::tr("输入地址去访问…"), &owner, [this, &pet] { showAddress(pet); })
            ->setObjectName("visitAddress");
        menu->addSeparator();
        menu->addAction(QObject::tr("说话…"), &owner, [this] { say(); })->setObjectName("visitSay");
        auto *gestures = menu->addMenu(QObject::tr("角色动作"));
        gestures->setObjectName("visitGestures");
        for (const auto &[key, title] : {std::pair{"wave", "挥手"},
                                         {"nod", "点头"},
                                         {"clap", "拍手"},
                                         {"peace", "比耶"},
                                         {"surprised", "惊讶"},
                                         {"thumbsup", "点赞"}})
            gestures->addAction(QString::fromUtf8(title), &owner, [this, key] {
                if (selected)
                    selected->motionController().preview(QString::fromLatin1(key));
            });
        auto *gameMenu = menu->addMenu(QObject::tr("邀请一起玩"));
        gameMenu->setObjectName("visitGameMenu");
        games.populateMenu(*gameMenu);
        menu->addSeparator();
        menu->addAction(QObject::tr("结束访问／停止等待"), &owner, [this] { stop(); })
            ->setObjectName("visitStop");
        QObject::connect(menu, &QMenu::aboutToShow, &owner, [this] { updateMenus(); });
        QObject::connect(&pet, &QObject::destroyed, &owner, [this, target = &pet] {
            // QObject destruction may already have cleared the guarded pointer.
            if (selectedIdentity == target)
                stop();
            actors.removeIf([target](const Actor &a) { return a.pet.isNull() || a.pet == target; });
        });
        updateMenus();
    }
    void sendFace()
    {
        if (!selected)
            return;
        ownFace = selected->visitPortrait();
        if (ownFace.isNull())
            return;
        link.SendFace(std::vector<std::uint8_t>(ownFace.constBits(),
                                                ownFace.constBits() + ownFace.sizeInBytes()),
                      ownFace.width());
    }
    void tick()
    {
        if (!selected)
            return;
        const double now = clock.elapsed() / 1000.;
        const auto status = link.State();
        if (status != told)
        {
            told = status;
            updateMenus();
            if (status == wire::Status::Connected)
            {
                games.setConnected(true);
                sendFace();
                std::wstring error;
                video =
                    link.PeerVideo() && wire::VideoAvailable() && encoder.Start(30, 1800000, error);
                if (wire::VideoAvailable())
                    decoder.Start(error);
                games.setPeer(actor(selected) ? actor(selected)->name : QString(),
                              QString::fromStdWString(link.PeerName()), ownFace, peerFace);
                tell(QObject::tr("%1 来做客了。").arg(QString::fromStdWString(link.PeerName())));
            }
            else if (status == wire::Status::Closed)
            {
                games.setConnected(false);
                guest->hide();
                bubble->hide();
                selected->setVisiting(false);
                tell(link.Problem().empty() ? QObject::tr("访问已结束。")
                                            : QString::fromStdWString(link.Problem()));
            }
        }
        if (status != wire::Status::Connected)
            return;
        link.SetAway(!selected->visibleOnDesktop());
        for (const auto &bytes : link.TakeGame())
            games.receive(
                QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size())));
        if (link.TakeKeyRequest())
            keyNext = true;
        if (link.TakeVideoGap())
        {
            std::wstring error;
            decoder.Start(error);
            decodingMarks.clear();
            link.AskForKey();
        }
        for (auto &coded : link.TakeVideo())
        {
            if (decodingMarks.size() >= 120)
            {
                decodingMarks.clear();
                link.AskForKey();
                break;
            }
            decodingMarks.push_back(coded.marks);
            std::vector<wire::VideoFrame> frames;
            if (!decoder.Decode(coded.bytes.data(), coded.bytes.size(), frames))
            {
                decodingMarks.clear();
                link.AskForKey();
                continue;
            }
            for (auto &frame : frames)
                if (!decodingMarks.empty())
                {
                    auto marks = std::move(decodingMarks.front());
                    decodingMarks.pop_front();
                    marks.pixels = std::move(frame.pixels);
                    lastPicture = std::move(marks);
                }
        }
        wire::Picture incoming;
        if (link.TakePicture(incoming))
            lastPicture = std::move(incoming);
        const auto floor = area();
        const auto snapshot = selected->visitFrame();
        if (lastPicture)
        {
            selected->setVisitFloor(std::min(double(lastPicture->floorHalf),
                                             floor.width() * .5 / snapshot.pixelsPerMetre));
            if (link.PeerHere() && selected->visibleOnDesktop())
                guest->picture(*lastPicture, floor, snapshot.pixelsPerMetre);
            else
            {
                guest->hide();
                bubble->hide();
            }
        }
        for (const auto &chat : link.TakeChats())
        {
            bubble->setProperty("speechText", QString::fromStdWString(chat));
            bubbleUntil = now + std::clamp(chat.size() * .09 + 3., 3., 18.);
        }
        if (now < bubbleUntil && guest->isVisible())
        {
            bubble->place(guest->speechHead(), floor, 12, {selected->confirmedGeometry()}, now);
            bubble->show();
            if (bubblePlacement)
                bubblePlacement->setNativePosition(bubble->pos(), true, false);
        }
        else
            bubble->hide();
        if (now - lastFace >= 1)
        {
            lastFace = now;
            std::vector<std::uint8_t> pixels;
            int side = 0;
            if (link.PeerFace(pixels, side))
            {
                peerFace = fromPixels(pixels, side, side);
                games.setPeer(actor(selected) ? actor(selected)->name : QString(),
                              QString::fromStdWString(link.PeerName()), ownFace, peerFace);
            }
        }
        if (!selected->visibleOnDesktop() || now < sendAt || snapshot.image.isNull())
            return;
        const bool moving =
            selected->activity() != PetActivity::Idle || selected->conversationBusy();
        sendAt = now + 1. / (moving ? 30 : 8);
        auto picture = pictureOf(snapshot, floor, ++number);
        if (!video)
        {
            link.SendPicture(picture);
            return;
        }
        if (link.VideoBacklog() > 512 * 1024)
            return;
        wire::Picture marks;
        auto frame = videoOf(picture, marks);
        if (encodingMarks.size() >= 120)
        {
            video = false;
            encodingMarks.clear();
            link.SendPicture(picture);
            return;
        }
        encodingMarks.push_back(std::move(marks));
        std::vector<std::vector<std::uint8_t>> coded;
        if (!encoder.Encode(frame, std::exchange(keyNext, false), now, coded))
        {
            video = false;
            encodingMarks.clear();
            link.SendPicture(picture);
            return;
        }
        for (auto &bytes : coded)
            if (!encodingMarks.empty())
            {
                link.SendVideo(encodingMarks.front(), bytes);
                encodingMarks.pop_front();
            }
    }
};

Visits::Visits(QObject *parent) : QObject(parent), impl(std::make_unique<Impl>(*this))
{
}
Visits::~Visits() = default;
void Visits::bind(DesktopPet &pet, const QString &name,
                  std::function<void(const QString &)> announce)
{
    impl->bind(pet, name, std::move(announce));
}
void Visits::unbind(DesktopPet &pet)
{
    if (impl->selected == &pet)
        impl->stop();
    for (const auto &a : impl->actors)
        if (a.pet == &pet && a.menu)
            delete a.menu.data();
    impl->actors.removeIf([&pet](const Impl::Actor &a) { return a.pet.isNull() || a.pet == &pet; });
    QObject::disconnect(&pet, nullptr, this, nullptr);
}
void Visits::setEnabled(bool enabled)
{
    impl->enabled = enabled;
    if (!enabled)
        impl->stop();
    impl->updateMenus();
}
bool Visits::enabled() const
{
    return impl->enabled;
}
bool Visits::listen(DesktopPet &pet, const QString &where, QString *error)
{
    return impl->start(
        pet,
        where.isEmpty() ? QString::number(MikuMikuDesktopPerch::Visit::Link::DefaultPort) : where,
        true, error);
}
bool Visits::join(DesktopPet &pet, const QString &address, QString *error)
{
    return impl->start(pet, address, false, error);
}
QString Visits::address() const
{
    return QString::fromStdWString(impl->link.Where());
}
MikuMikuDesktopPerch::Visit::Status Visits::state() const
{
    return impl->link.State();
}
void Visits::stop()
{
    impl->stop();
}
} // namespace mmp::qtapp
