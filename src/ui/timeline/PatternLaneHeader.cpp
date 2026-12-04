#include "PatternLaneHeader.h"
#include "PlaylistLanes.h"
#include "utils/ThemeManager.h"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace OpenDaw {

namespace {

constexpr int kStripWidth = metrics::kTrackColourStrip + 3;
constexpr int kLedSize = 12;
constexpr int kSoloWidth = 20;
constexpr int kButtonHeight = 16;

QColor blend(const QColor& a, const QColor& b, double t)
{
    return QColor(int(a.red() * (1.0 - t) + b.red() * t), int(a.green() * (1.0 - t) + b.green() * t),
                  int(a.blue() * (1.0 - t) + b.blue() * t));
}

QColor defaultLaneColour()
{
    return ThemeManager::instance().current().accent.darker(130);
}

} // namespace

// ── One lane ────────────────────────────────────────────────────────────────

PatternLaneRow::PatternLaneRow(int lane, QWidget* parent) : QWidget(parent), lane_(lane)
{
    setAccessibleName("Playlist Track Header");
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    info_.lane = lane;
    info_.name = PatternManager::defaultPlaylistLaneName(lane);
    auto& theme = ThemeManager::instance().current();

    muteBtn_ = new QPushButton(this);
    muteBtn_->setAccessibleName("Mute Playlist Track");
    muteBtn_->setCheckable(true);   // checked = the lane plays (the LED is lit)
    muteBtn_->setFixedSize(kLedSize + 4, kLedSize + 4);
    muteBtn_->setCursor(Qt::PointingHandCursor);
    connect(muteBtn_, &QPushButton::clicked, this, [this](bool lit) { emit muteToggled(lane_, !lit); });

    nameLabel_ = new QLabel(this);
    nameLabel_->setAccessibleName("Playlist Track Name");
    nameLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    nameLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    nameLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);   // the row handles clicks

    soloBtn_ = new QPushButton(QStringLiteral("S"), this);
    soloBtn_->setAccessibleName("Solo Playlist Track");
    soloBtn_->setToolTip("Solo: only the soloed playlist tracks play");
    soloBtn_->setCheckable(true);
    soloBtn_->setFixedSize(kSoloWidth, kButtonHeight);
    soloBtn_->setStyleSheet(
        QString("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                "border-radius: 3px; font-weight: bold; font-size: 10px; padding: 0px; }"
                "QPushButton:hover { background: %5; color: %7; }"
                "QPushButton:checked { background: %4; color: #111; border-color: %6; }")
            .arg(theme.background.name(), theme.textDim.name(), theme.border.name(),
                 theme.soloButton.name(), theme.surfaceLight.name(),
                 theme.soloButton.darker(130).name(), theme.text.name()));
    connect(soloBtn_, &QPushButton::clicked, this, [this](bool on) { emit soloToggled(lane_, on); });

    setInfo(info_);
}

void PatternLaneRow::setInfo(const PlaylistLaneInfo& info)
{
    lane_ = info.lane;
    info_ = info;
    if (!editor_) nameLabel_->setText(info_.name);
    setToolTip(QString("%1\nDouble-click the name to rename, right-click for more").arg(info_.name));
    updateButtons();
    update();
}

void PatternLaneRow::updateButtons()
{
    auto& theme = ThemeManager::instance().current();
    {
        const QSignalBlocker b1(muteBtn_), b2(soloBtn_);
        muteBtn_->setChecked(!info_.muted);
        soloBtn_->setChecked(info_.solo);
    }
    // The LED: green while the lane plays, dark when muted, dim while another
    // lane is soloed.
    QColor led = theme.meterGreen;
    if (info_.muted) led = theme.controlTrack.lighter(160);
    else if (info_.effectivelyMuted) led = blend(theme.meterGreen, theme.controlTrack, 0.65);
    const QString css =
        QString("QPushButton { background: qradialgradient(cx:0.4, cy:0.35, radius:0.7, fx:0.4, fy:0.35, "
                "stop:0 %1, stop:1 %2); border: 1px solid %3; border-radius: %4px; margin: 2px; }"
                "QPushButton:hover { border-color: %5; }")
            .arg(led.lighter(130).name(), led.name(), theme.separator.name())
            .arg(kLedSize / 2)
            .arg(theme.text.name());
    if (muteBtn_->styleSheet() != css) muteBtn_->setStyleSheet(css);
    muteBtn_->setToolTip(info_.muted ? "Muted: click to unmute"
                         : info_.effectivelyMuted ? "Silent while another playlist track is soloed: click to mute"
                                                  : "Playing: click to mute");
    QString labelCss = QString("QLabel { color: %1; font-size: 11px; %2 background: transparent; }")
                           .arg((info_.effectivelyMuted ? theme.textDim : theme.text).name(),
                                info_.customName ? "font-weight: bold;" : "");
    if (nameLabel_->styleSheet() != labelCss) nameLabel_->setStyleSheet(labelCss);
}

QRect PatternLaneRow::stripRect() const
{
    return QRect(0, 0, kStripWidth, height());
}

void PatternLaneRow::layoutChildren()
{
    const int h = height();
    const int cy = h / 2;
    int x = kStripWidth + 4;
    muteBtn_->move(x, cy - muteBtn_->height() / 2);
    x += muteBtn_->width() + 4;
    const int soloX = width() - kSoloWidth - 6;
    soloBtn_->move(soloX, cy - kButtonHeight / 2);
    const int nameH = std::min(h, 20);
    const QRect nameRect(x, cy - nameH / 2, std::max(10, soloX - 4 - x), nameH);
    nameLabel_->setGeometry(nameRect);
    if (editor_) editor_->setGeometry(nameRect.adjusted(-2, 0, 0, 0));
}

void PatternLaneRow::resizeEvent(QResizeEvent*)
{
    layoutChildren();
}

void PatternLaneRow::paintEvent(QPaintEvent*)
{
    auto& theme = ThemeManager::instance().current();
    QPainter p(this);
    const QColor colour = playlist::laneColour(info_, defaultLaneColour());
    QColor bg = (lane_ % 2 == 0) ? theme.surface : theme.surface.lighter(106);
    // A faint wash of the lane colour, like a track header's.
    if (info_.colour.isValid()) bg = blend(bg, colour, 0.12);
    p.fillRect(rect(), bg);
    p.fillRect(stripRect(), info_.effectivelyMuted ? colour.darker(170) : colour);
    p.fillRect(QRect(width() - 1, 0, 1, height()), theme.separator);
}

void PatternLaneRow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && stripRect().adjusted(0, 0, 3, 0).contains(event->pos())) {
        emit colourRequested(lane_);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PatternLaneRow::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && event->pos().x() > stripRect().right() + 3) {
        startRename();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void PatternLaneRow::contextMenuEvent(QContextMenuEvent* event)
{
    emit menuRequested(lane_, event->globalPos());
    event->accept();
}

void PatternLaneRow::startRename()
{
    if (editor_) {
        editor_->setFocus();
        return;
    }
    auto& theme = ThemeManager::instance().current();
    auto* edit = new QLineEdit(this);
    edit->setAccessibleName("Rename Playlist Track");
    edit->setText(info_.name);
    edit->selectAll();
    edit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    edit->setStyleSheet(
        QString("QLineEdit { background: %1; color: %2; border: 1px solid %3; "
                "font-size: 11px; padding: 0px 3px; border-radius: 3px; }")
            .arg(theme.background.name(), theme.text.name(), theme.accent.name()));
    edit->installEventFilter(this);
    editor_ = edit;
    finishing_ = false;
    layoutChildren();
    nameLabel_->hide();
    edit->show();
    edit->setFocus(Qt::OtherFocusReason);
    // Enter and clicking away commit (editingFinished); Esc cancels (eventFilter).
    connect(edit, &QLineEdit::editingFinished, this, [this]() { finishRename(true); });
}

void PatternLaneRow::finishRename(bool commit)
{
    if (!editor_ || finishing_) return;
    finishing_ = true;
    QLineEdit* edit = editor_.data();
    const QString text = edit->text().trimmed();
    editor_ = nullptr;
    edit->removeEventFilter(this);
    edit->hide();          // may emit editingFinished again: finishing_ ignores it
    edit->deleteLater();
    nameLabel_->show();
    finishing_ = false;
    if (!commit || text == info_.name) return;
    // Empty = back to the default name.
    nameLabel_->setText(text.isEmpty() ? PatternManager::defaultPlaylistLaneName(lane_) : text);
    emit renameRequested(lane_, text);
}

bool PatternLaneRow::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == editor_.data() && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            finishRename(false);
            return true;
        }
    }
    // Esc must reach the editor, not a window shortcut.
    if (obj == editor_.data() && event->type() == QEvent::ShortcutOverride) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            event->accept();
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

// ── The column ──────────────────────────────────────────────────────────────

PatternLaneHeader::PatternLaneHeader(QWidget* parent) : QWidget(parent)
{
    setAccessibleName("Playlist Lanes Header");
    setFixedWidth(metrics::kTrackHeaderWidth);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setLanes(1, 40.0);
}

PatternLaneRow* PatternLaneHeader::row(int lane) const
{
    return lane >= 0 && lane < rows_.size() ? rows_[lane] : nullptr;
}

void PatternLaneHeader::startRename(int lane)
{
    if (auto* r = row(lane)) r->startRename();
}

void PatternLaneHeader::setLanes(int count, double laneHeight, const QVector<PlaylistLaneInfo>& lanes)
{
    count = std::max(1, count);
    laneHeight = std::max(8.0, laneHeight);
    const int h = std::max(1, int(std::round(count * laneHeight)) - 1);
    count_ = count;
    laneHeight_ = laneHeight;
    if (height() != h) setFixedHeight(h);

    // Rows are reused (an open name editor survives a refresh).
    while (rows_.size() > count) {
        auto* r = rows_.takeLast();
        r->hide();
        r->deleteLater();
    }
    while (rows_.size() < count) {
        auto* r = new PatternLaneRow(int(rows_.size()), this);
        connect(r, &PatternLaneRow::muteToggled, this, &PatternLaneHeader::muteToggled);
        connect(r, &PatternLaneRow::soloToggled, this, &PatternLaneHeader::soloToggled);
        connect(r, &PatternLaneRow::renameRequested, this, &PatternLaneHeader::renameRequested);
        connect(r, &PatternLaneRow::colourRequested, this, &PatternLaneHeader::colourRequested);
        connect(r, &PatternLaneRow::menuRequested, this, &PatternLaneHeader::laneMenuRequested);
        rows_.push_back(r);
        r->show();
    }
    for (int i = 0; i < count; ++i) {
        PlaylistLaneInfo info;
        if (i < lanes.size() && lanes[i].lane == i) {
            info = lanes[i];
        } else {
            info.lane = i;
            info.name = PatternManager::defaultPlaylistLaneName(i);
        }
        auto* r = rows_[i];
        r->setInfo(info);
        // Each row is 1px shorter than its lane: the line between lanes.
        const int top = int(std::round(i * laneHeight));
        const int bottom = int(std::round((i + 1) * laneHeight)) - 1;
        r->setGeometry(0, top, width(), std::max(1, std::min(bottom, h) - top));
    }
    update();
}

void PatternLaneHeader::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), ThemeManager::instance().current().separator);
}

} // namespace OpenDaw
