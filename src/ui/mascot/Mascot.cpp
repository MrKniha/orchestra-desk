#include "od/ui/mascot/Mascot.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QEvent>
#include <QPainter>
#include <QPainterPath>

namespace od::ui {
namespace {

constexpr int kFrameMs = 33;  // ~30 fps is enough for slow breathing
constexpr std::int64_t kBreathMs = 3000;
constexpr std::int64_t kBlinkMs = 140;
constexpr std::int64_t kBlendMs = 200;      // spec 15.2: 150-250 ms
constexpr std::int64_t kOrbitMs = 1200;     // thinking dots
constexpr std::int64_t kSwayMs = 1600;      // working tilt period
constexpr std::int64_t kHopEveryMs = 2000;  // waiting_approval
constexpr std::int64_t kHopMs = 400;
constexpr std::int64_t kBounceMs = 500;    // success
constexpr std::int64_t kSuccessMs = 1500;  // then back to idle
constexpr std::int64_t kShakeMs = 300;     // error
constexpr double kPi = std::numbers::pi;

QColor bodyColor(const DesignTokens& t) {
  return t.dark ? QColor(0xE0, 0x8A, 0x6C) : QColor(0xD9, 0x77, 0x57);
}

double easeInOut(double x) {
  return 0.5 - 0.5 * std::cos(kPi * x);
}

double lerp(double a, double b, double t) {
  return a + (b - a) * t;
}

double phaseOf(std::int64_t ms, std::int64_t period) {
  return static_cast<double>(ms % period) / static_cast<double>(period);  // 0..1
}

}  // namespace

MascotPose basePose(MascotState state, const DesignTokens& t) {
  MascotPose p;
  p.antennaColor = t.dark ? QColor(0xFF, 0xE0, 0xB2) : QColor(0xF5, 0xB0, 0x41);
  switch (state) {
    case MascotState::Idle:
      break;
    case MascotState::Listening:
      p.gazeY = 0.6;
      p.antennaPulse = 1.0;
      break;
    case MascotState::Thinking:
      p.gazeX = 0.6;
      p.gazeY = -0.6;
      p.orbitPhase = 0.0;
      p.antennaPulse = 0.5;
      break;
    case MascotState::Working:
      p.eyeOpenness = 0.7;
      p.antennaPulse = 0.7;
      break;
    case MascotState::WaitingApproval:
      p.bubble = Bubble::Question;
      break;
    case MascotState::Success:
      p.eyeShape = EyeShape::Happy;
      break;
    case MascotState::Error:
      p.eyeShape = EyeShape::Cross;
      p.antennaColor = t.danger;
      break;
    case MascotState::Offline:
      p.eyeShape = EyeShape::Closed;
      p.greyed = true;
      p.antennaColor = t.textMuted;
      break;
  }
  return p;
}

MascotPose mixPoses(const MascotPose& from, const MascotPose& to, double t) {
  t = std::clamp(t, 0.0, 1.0);
  MascotPose m = to;
  m.bodyScale = lerp(from.bodyScale, to.bodyScale, t);
  m.tiltDeg = lerp(from.tiltDeg, to.tiltDeg, t);
  m.offsetX = lerp(from.offsetX, to.offsetX, t);
  m.offsetY = lerp(from.offsetY, to.offsetY, t);
  m.eyeOpenness = lerp(from.eyeOpenness, to.eyeOpenness, t);
  m.gazeX = lerp(from.gazeX, to.gazeX, t);
  m.gazeY = lerp(from.gazeY, to.gazeY, t);
  m.antennaPulse = lerp(from.antennaPulse, to.antennaPulse, t);
  const QColor a = from.antennaColor.isValid() ? from.antennaColor : to.antennaColor;
  m.antennaColor = QColor::fromRgbF(static_cast<float>(lerp(a.redF(), to.antennaColor.redF(), t)),
                                    static_cast<float>(lerp(a.greenF(), to.antennaColor.greenF(), t)),
                                    static_cast<float>(lerp(a.blueF(), to.antennaColor.blueF(), t)));
  if (t < 0.5) {
    m.eyeShape = from.eyeShape;
    m.bubble = from.bubble;
    m.greyed = from.greyed;
    m.orbitPhase = from.orbitPhase;
  }
  return m;
}

MascotState mascotStateFor(const MascotInputs& in) noexcept {
  if (in.offline) return MascotState::Offline;
  if (in.pendingApprovals > 0) return MascotState::WaitingApproval;
  if (in.error) return MascotState::Error;
  if (in.toolsRunning || in.agentsRunning > 0) return MascotState::Working;
  if (in.generating) return MascotState::Thinking;
  if (in.typing) return MascotState::Listening;
  if (in.succeeded) return MascotState::Success;
  return MascotState::Idle;
}

void paintMascot(QPainter& p, const QRectF& rect, const MascotPose& pose, const DesignTokens& t) {
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  const double s = std::min(rect.width(), rect.height());
  const QPointF c = rect.center() + QPointF(pose.offsetX * s, pose.offsetY * s);
  p.translate(c);
  p.rotate(pose.tiltDeg);
  p.scale(pose.bodyScale, pose.bodyScale);

  const bool small = s <= 24;
  // Body: squircle 1.1:1, radius ~38 % of width, sits below the antenna.
  const double bw = s * (small ? 0.86 : 0.74);
  const double bh = bw / 1.1;
  const QRectF body(-bw / 2, -bh / 2 + s * 0.08, bw, bh);
  QColor fill = bodyColor(t);
  if (pose.greyed) {
    fill = QColor::fromHslF(fill.hslHueF(), fill.hslSaturationF() * 0.25F, fill.lightnessF());
  }
  QLinearGradient grad(body.topLeft(), body.bottomLeft());
  grad.setColorAt(0, fill.lighter(112));
  grad.setColorAt(1, fill.darker(108));
  p.setPen(QPen(fill.darker(140), std::max(1.0, s / 64)));
  p.setBrush(grad);
  p.drawRoundedRect(body, bw * 0.38, bw * 0.38);

  // Antenna: short line + round tip.
  const QPointF base(0, body.top());
  const QPointF tip(0, body.top() - s * 0.14);
  p.setPen(QPen(fill.darker(140), std::max(1.0, s / 40), Qt::SolidLine, Qt::RoundCap));
  p.drawLine(base, tip);
  const double tipR = std::max(1.5, s * 0.055);
  if (pose.antennaPulse > 0) {
    QColor glow = pose.antennaColor;
    glow.setAlphaF(static_cast<float>(0.35 * pose.antennaPulse));
    p.setPen(Qt::NoPen);
    p.setBrush(glow);
    p.drawEllipse(tip, tipR * 2, tipR * 2);
  }
  p.setPen(Qt::NoPen);
  p.setBrush(pose.antennaColor);
  p.drawEllipse(tip, tipR, tipR);

  if (pose.orbitPhase >= 0 && !small) {
    for (int i = 0; i < 3; ++i) {
      const double a = 2 * std::numbers::pi * (pose.orbitPhase + i / 3.0);
      p.drawEllipse(tip + QPointF(std::cos(a) * tipR * 3, std::sin(a) * tipR * 1.6), tipR * 0.5, tipR * 0.5);
    }
  }

  // Legs.
  if (!small) {
    p.setBrush(fill.darker(115));
    const double lw = bw * 0.12;
    const double lh = s * 0.08;
    for (const double x : {-bw * 0.2, bw * 0.2}) {
      p.drawRoundedRect(QRectF(x - lw / 2, body.bottom() - lh * 0.3, lw, lh), lw / 2, lw / 2);
    }
  }

  // Eyes: vertical ovals in the upper half, gap ~1.2 x eye width.
  const QColor eyeColor = t.dark ? QColor(0xFF, 0xF8, 0xE7) : QColor(0x1A, 0x14, 0x12);
  const double ew = bw * 0.13;
  const double eh = bh * 0.32;
  const double gap = ew * 1.2;
  const double ey = body.top() + bh * 0.42 + pose.gazeY * eh * 0.15;
  for (const int side : {-1, 1}) {
    const QPointF ec(side * (gap / 2 + ew / 2) + pose.gazeX * ew * 0.3, ey);
    p.setPen(QPen(eyeColor, std::max(1.0, s / 36), Qt::SolidLine, Qt::RoundCap));
    switch (pose.eyeShape) {
      case EyeShape::Open: {
        const double h = std::max(eh * pose.eyeOpenness, s / 48);
        p.setPen(Qt::NoPen);
        p.setBrush(eyeColor);
        p.drawEllipse(ec, ew / 2, h / 2);
        if (pose.eyeOpenness > 0.5 && !small) {
          p.setBrush(QColor(255, 255, 255, t.dark ? 160 : 230));
          p.drawEllipse(ec + QPointF(ew * 0.18, -h * 0.22), ew * 0.16, ew * 0.16);
        }
        break;
      }
      case EyeShape::Closed:
        p.drawLine(ec + QPointF(-ew / 2, 0), ec + QPointF(ew / 2, 0));
        break;
      case EyeShape::Happy: {
        QPainterPath arc;
        arc.moveTo(ec + QPointF(-ew / 2, eh * 0.1));
        arc.quadTo(ec + QPointF(0, -eh * 0.35), ec + QPointF(ew / 2, eh * 0.1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(arc);
        break;
      }
      case EyeShape::Cross:
        p.drawLine(ec + QPointF(-ew / 2, -ew / 2), ec + QPointF(ew / 2, ew / 2));
        p.drawLine(ec + QPointF(-ew / 2, ew / 2), ec + QPointF(ew / 2, -ew / 2));
        break;
    }
  }

  if (pose.bubble == Bubble::Question && !small) {
    p.resetTransform();
    const QRectF b(rect.right() - s * 0.34, rect.top(), s * 0.32, s * 0.28);
    p.setPen(QPen(t.border, 1));
    p.setBrush(t.surface);
    p.drawRoundedRect(b, b.height() / 3, b.height() / 3);
    QFont f = p.font();
    f.setPixelSize(std::max(8, static_cast<int>(b.height() * 0.7)));
    f.setBold(true);
    p.setFont(f);
    p.setPen(t.accent);
    p.drawText(b, Qt::AlignCenter, QStringLiteral("?"));
  }
  p.restore();
}

// ---- MascotAnimator ----

MascotAnimator::MascotAnimator(std::uint32_t seed, QObject* parent)
    : QObject(parent), tokens_(tokensFor(false)), rng_(seed) {
  timer_.setInterval(kFrameMs);
  timer_.setTimerType(Qt::CoarseTimer);
  connect(&timer_, &QTimer::timeout, this, &MascotAnimator::tick);
  pose_ = basePose(state_, tokens_);
  scheduleBlink(0);
}

void MascotAnimator::setState(MascotState state) {
  if (state == state_) return;
  from_ = pose_;
  blending_ = !reduced_;
  state_ = state;
  stateStartMs_ = lastMs_;
  pose_ = reduced_ ? basePose(state_, tokens_) : mixPoses(from_, animated(lastMs_), 0.0);
  emit stateChanged(state_);
  emit poseChanged();
}

void MascotAnimator::setTokens(const DesignTokens& tokens) {
  tokens_ = tokens;
  blending_ = false;
  pose_ = basePose(state_, tokens_);
  emit poseChanged();
}

void MascotAnimator::setReducedMotion(bool reduced) {
  reduced_ = reduced;
  blending_ = false;
  pose_ = basePose(state_, tokens_);
  emit poseChanged();
}

void MascotAnimator::setRunning(bool running) {
  if (running && !timer_.isActive()) {
    clock_.start();
    lastMs_ = 0;
    stateStartMs_ = 0;
    blending_ = false;
    scheduleBlink(0);
    timer_.start();
  } else if (!running) {
    timer_.stop();
  }
}

void MascotAnimator::scheduleBlink(std::int64_t fromMs) {
  std::uniform_int_distribution<int> gap(3000, 7000);
  std::uniform_int_distribution<int> chance(0, 4);
  nextBlinkMs_ = fromMs + gap(rng_);
  doubleBlink_ = chance(rng_) == 0;  // ~20 % double blinks
}

MascotPose MascotAnimator::animated(std::int64_t ms) {
  MascotPose p = basePose(state_, tokens_);
  if (reduced_) {
    return p;  // static poses only (spec 15.4)
  }
  const std::int64_t local = std::max<std::int64_t>(0, ms - stateStartMs_);
  switch (state_) {
    case MascotState::Idle:
    case MascotState::Offline: {
      const auto period = state_ == MascotState::Offline ? kBreathMs * 2 : kBreathMs;
      const double phase = phaseOf(ms, period);
      p.bodyScale = 1.0 + 0.02 * easeInOut(phase < 0.5 ? phase * 2 : (1 - phase) * 2);
      break;
    }
    case MascotState::Thinking: {
      p.orbitPhase = phaseOf(ms, kOrbitMs);
      p.antennaPulse = 0.5 + 0.5 * std::sin(2 * kPi * p.orbitPhase);
      break;
    }
    case MascotState::Working: {
      p.tiltDeg = 2.0 * std::sin(2 * kPi * phaseOf(ms, kSwayMs));
      p.antennaPulse = (ms / 300) % 2 == 0 ? 1.0 : 0.3;  // blinks with the activity rhythm
      break;
    }
    case MascotState::WaitingApproval: {
      const std::int64_t inCycle = local % kHopEveryMs;
      if (inCycle < kHopMs) {
        p.offsetY = -0.03 * std::sin(kPi * static_cast<double>(inCycle) / kHopMs);  // ~3 px at 100 px
      }
      break;
    }
    case MascotState::Success: {
      if (local < kBounceMs) {
        p.offsetY = -0.06 * std::sin(kPi * static_cast<double>(local) / kBounceMs);
      }
      break;
    }
    case MascotState::Error: {
      if (local < kShakeMs) {
        const double decay = 1.0 - static_cast<double>(local) / kShakeMs;
        p.offsetX = 0.03 * decay * std::sin(2 * kPi * static_cast<double>(local) / 75.0);
      }
      break;
    }
    case MascotState::Listening:
      break;
  }
  if (state_ == MascotState::Idle && p.eyeShape == EyeShape::Open) {
    const std::int64_t blinkEnd = nextBlinkMs_ + (doubleBlink_ ? 2 * kBlinkMs + 80 : kBlinkMs);
    if (ms >= nextBlinkMs_ && ms < blinkEnd) {
      std::int64_t b = ms - nextBlinkMs_;
      if (doubleBlink_ && b >= kBlinkMs + 80) {
        b -= kBlinkMs + 80;
      }
      if (b < kBlinkMs) {
        const double x = static_cast<double>(b) / static_cast<double>(kBlinkMs);  // 0..1
        p.eyeOpenness = 1.0 - 0.9 * (x < 0.5 ? x * 2 : (1 - x) * 2);              // 1 -> 0.1 -> 1
      }
    } else if (ms >= blinkEnd) {
      scheduleBlink(ms);
    }
  }
  return p;
}

MascotPose MascotAnimator::poseAt(std::int64_t ms) {
  ms = std::max(ms, lastMs_);
  lastMs_ = ms;
  if (state_ == MascotState::Success && ms - stateStartMs_ >= kSuccessMs) {
    setState(MascotState::Idle);  // success is a moment, not a state to stay in
  }
  MascotPose p = animated(ms);
  if (blending_) {
    const std::int64_t t = ms - stateStartMs_;
    if (t >= kBlendMs) {
      blending_ = false;
    } else {
      p = mixPoses(from_, p, easeInOut(static_cast<double>(t) / kBlendMs));
    }
  }
  return p;
}

void MascotAnimator::tick() {
  pose_ = poseAt(clock_.elapsed());
  emit poseChanged();
}

// ---- MascotWidget ----

MascotWidget::MascotWidget(int sizePx, QWidget* parent) : QWidget(parent), size_(sizePx), tokens_(tokensFor(false)) {
  setFixedSize(sizePx, sizePx);
  setAccessibleName(QStringLiteral("Bystrík"));
  setAccessibleDescription(tr("Application mascot showing what the assistant is doing"));
  setAttribute(Qt::WA_TranslucentBackground);
  connect(&animator_, &MascotAnimator::poseChanged, this, qOverload<>(&QWidget::update));
}

void MascotWidget::setTokens(const DesignTokens& tokens) {
  tokens_ = tokens;
  animator_.setTokens(tokens);
}

void MascotWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter p(this);
  MascotPose pose = animator_.pose();
  if (size_ <= 24) {  // status bar: static pose + blink, saves CPU and avoids jitter
    pose.bodyScale = 1.0;
    pose.tiltDeg = 0;
    pose.offsetX = 0;
    pose.offsetY = 0;
  }
  paintMascot(p, QRectF(rect()), pose, tokens_);
}

void MascotWidget::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  window()->installEventFilter(this);  // pause while the window is minimised
  animator_.setRunning(!window()->isMinimized());
}

bool MascotWidget::eventFilter(QObject* watched, QEvent* event) {
  if (watched == window() && event->type() == QEvent::WindowStateChange) {
    animator_.setRunning(isVisible() && !window()->isMinimized());
  }
  return QWidget::eventFilter(watched, event);
}

void MascotWidget::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  animator_.setRunning(false);
}

}  // namespace od::ui
