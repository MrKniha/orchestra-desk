#pragma once

#include <cstdint>
#include <random>

#include <QColor>
#include <QElapsedTimer>
#include <QObject>
#include <QRectF>
#include <QTimer>
#include <QWidget>

#include "od/ui/theme/Theme.hpp"

class QPainter;

namespace od::ui {

// Spec 15.2: every state has its animation; transitions interpolate the pose over 200 ms.
enum class MascotState { Idle, Listening, Thinking, Working, WaitingApproval, Success, Error, Offline };

enum class EyeShape { Open, Closed, Happy, Cross };
enum class Bubble { None, Question };

// Every drawing parameter of Bystrík (spec 15.4). Units are relative to the widget size.
struct MascotPose {
  double bodyScale = 1.0;
  double tiltDeg = 0.0;
  double offsetX = 0.0;      // fraction of width (error shake)
  double offsetY = 0.0;      // fraction of height
  double eyeOpenness = 1.0;  // 0 = shut, 1 = open
  EyeShape eyeShape = EyeShape::Open;
  double gazeX = 0.0;  // -1..1
  double gazeY = 0.0;  // -1..1
  QColor antennaColor;
  double antennaPulse = 0.0;  // 0..1 glow
  Bubble bubble = Bubble::None;
  double orbitPhase = -1.0;  // <0 = no orbiting dots, else 0..1
  bool greyed = false;
};

// Static pose of a state (no motion), with theme-dependent colours.
[[nodiscard]] MascotPose basePose(MascotState state, const DesignTokens& tokens);

// Pure vector drawing (no bitmaps), 16..256 px. Legs are hidden at <= 24 px.
void paintMascot(QPainter& p, const QRectF& rect, const MascotPose& pose, const DesignTokens& tokens);

// Blend of two poses: numbers interpolate, eye shape and bubble switch half-way (t = 0..1).
[[nodiscard]] MascotPose mixPoses(const MascotPose& from, const MascotPose& to, double t);

// What the app is doing, reduced to the mascot's state (spec 15.2/15.3). Highest priority first: offline,
// waiting for approval, error, working (tools or agents), thinking (model streams), listening (user types), success.
struct MascotInputs {
  bool offline = false;
  int pendingApprovals = 0;
  bool error = false;
  bool toolsRunning = false;
  int agentsRunning = 0;
  bool generating = false;
  bool typing = false;
  bool succeeded = false;  // a task or answer just finished
};
[[nodiscard]] MascotState mascotStateFor(const MascotInputs& in) noexcept;

// Drives MascotPose over time (spec 15.2): idle breathing (1.00..1.02, 3 s) and random blinks every 3..7 s
// (100% -> 10% -> 100% in 140 ms, sometimes double), thinking orbit (1.2 s), working sway (+-2 deg), approval hop
// every 2 s, success bounce then back to idle, error shake (+-3 px, 300 ms), slow offline breathing. A state change
// blends from the current pose over 200 ms. Reduced motion shows static poses only. Injectable seed for tests.
class MascotAnimator final : public QObject {
  Q_OBJECT

 public:
  explicit MascotAnimator(std::uint32_t seed = std::random_device{}(), QObject* parent = nullptr);

  void setState(MascotState state);
  [[nodiscard]] MascotState state() const noexcept { return state_; }
  void setTokens(const DesignTokens& tokens);
  void setReducedMotion(bool reduced);
  [[nodiscard]] bool reducedMotion() const noexcept { return reduced_; }
  void setRunning(bool running);  // false while hidden/minimised: no timer, no CPU
  [[nodiscard]] bool isRunning() const noexcept { return timer_.isActive(); }

  // Pose at `ms` since animation start (deterministic; used by tick() and tests). Time only moves forward.
  [[nodiscard]] MascotPose poseAt(std::int64_t ms);
  [[nodiscard]] const MascotPose& pose() const noexcept { return pose_; }

 signals:
  void poseChanged();
  void stateChanged(od::ui::MascotState state);  // also when success returns to idle by itself

 private:
  void tick();
  void scheduleBlink(std::int64_t fromMs);
  [[nodiscard]] MascotPose animated(std::int64_t ms);

  MascotState state_ = MascotState::Idle;
  DesignTokens tokens_;
  MascotPose pose_;
  bool reduced_ = false;
  std::mt19937 rng_;
  std::int64_t nextBlinkMs_ = 0;
  bool doubleBlink_ = false;
  std::int64_t lastMs_ = 0;        // time of the last pose
  std::int64_t stateStartMs_ = 0;  // when the current state began
  MascotPose from_;                // pose the transition starts from
  bool blending_ = false;
  QTimer timer_;
  QElapsedTimer clock_;
};

class MascotWidget final : public QWidget {
  Q_OBJECT

 public:
  // Sizes <= 24 px (status bar) skip breathing: static pose + blink only (spec 15.3.3).
  explicit MascotWidget(int sizePx, QWidget* parent = nullptr);

  [[nodiscard]] MascotAnimator& animator() noexcept { return animator_; }
  void setTokens(const DesignTokens& tokens);
  [[nodiscard]] QSize sizeHint() const override { return {size_, size_}; }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  int size_;
  DesignTokens tokens_;
  MascotAnimator animator_;
};

}  // namespace od::ui
