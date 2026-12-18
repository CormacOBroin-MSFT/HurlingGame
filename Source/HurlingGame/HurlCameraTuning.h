#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlCameraTuning.generated.h"

/**
 * Phase 1 Camera & Replay Tuning DataAsset (HurlingGame Playtest Fixes Plan).
 * All tunables for smoothness, input filtering, hysteresis, dead zone, occlusion,
 * framing solver, Pro Angled / Broadcast / End-to-End modes, dead-ball rigs, and replays
 * live here — zero magic numbers in .cpp.
 *
 * Units: centimetres (cm = metres * 100), cm/s (m/s * 100), degrees, seconds, normalized fractions.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlCameraTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	UHurlCameraTuning();

	/** Returns /Game/Ashfield/Data/DA_HurlCameraTuning if present, else the CDO with verified defaults. */
	static const UHurlCameraTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Camera")
	static bool SaveDefaultAsset();
#endif

	// =========================================================================
	// 1.2.2 / 1.2.3 / 1.2.6 — Smoothness, Visual Root & Target-Switch Springs
	// =========================================================================
	/** Maximum per-frame DeltaTime accepted before clamping (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.01", ClampMax = "0.25"))
	float MaxDeltaTimeSec = 0.10f;

	/** Maximum internal integration substep for 30/60/144 fps path invariance (seconds; default 1/240 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.001", ClampMax = "0.016"))
	float MaxSubstepSec = 1.f / 240.f;

	/** Half-life smoothing the player's visual mesh root to absorb 1-frame capsule steps (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.01", ClampMax = "0.25"))
	float VisualRootHalfLifeSec = 0.06f;

	/** Target-switch spring blend duration when active player or focus target changes (0.4-0.6 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.35", ClampMax = "0.80"))
	float TargetSwitchBlendSec = 0.50f;

	/** Spring half-life used to blend active-player position across a target switch (seconds; settles over 0.4-0.6 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.06", ClampMax = "0.50"))
	float TargetSwitchHalfLifeSec = 0.11f;

	/** Camera position critically damped spring half-life for horizontal pitch tracking (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.10", ClampMax = "2.50"))
	float PositionHalfLifeSec = 0.34f;

	/** Slower vertical elevation & stand-pullback half-life so camera height/zoom glides calmly with zero turnaround bob (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.20", ClampMax = "2.50"))
	float HeightPullbackHalfLifeSec = 0.90f;

	/** Filtered-velocity feedforward gain canceling steady-state spring ramp lag while keeping acceleration gentle (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float VelocityFeedforwardGain = 0.0f;

	/** Maximum planar velocity-feedforward lead applied to desired camera position (cm; 14 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.0", ClampMax = "2500.0"))
	float VelocityFeedforwardMaxCm = 1400.f;

	/** Camera look-target critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.04", ClampMax = "0.80"))
	float LookTargetHalfLifeSec = 0.12f;

	/** Camera orientation critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.05", ClampMax = "0.80"))
	float RotationHalfLifeSec = 0.12f;

	/** Snappy aim (look-target & rotation) half-life blended in when tracking a 30 m/s shot or puck-out from a stationary striker (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.03", ClampMax = "0.25"))
	float LongBallFlightAimHalfLifeSec = 0.05f;

	/** Camera FOV spring half-life when zooming out to frame separated points (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.05", ClampMax = "1.00"))
	float FovZoomOutHalfLifeSec = 0.075f;

	/** Camera FOV spring half-life when tightening back in (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.15", ClampMax = "1.50"))
	float FovZoomInHalfLifeSec = 0.60f;

	/** Ball position smoother half-life during low-speed loose/contested scrambles (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.05", ClampMax = "0.80"))
	float LooseBallHalfLifeSec = 0.16f;

	/** Tight ball position filter half-life during fast loose/bouncing balls (> 9 m/s) to avoid aim lag (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.01", ClampMax = "0.15"))
	float FastLooseBallHalfLifeSec = 0.035f;

	/** Speed range over which loose-ball smoothing adapts from scramble damping to fast-ball tracking (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "100.0", ClampMax = "1500.0"))
	float FastLooseBallMinSpeedCmS = 350.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "300.0", ClampMax = "2500.0"))
	float FastLooseBallMaxSpeedCmS = 900.f;

	/** Light ball position filter half-life during carried play to remove hand-bob jitter (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.01", ClampMax = "0.25"))
	float ActiveBallHalfLifeSec = 0.06f;

	/** Tight ball position filter half-life during smooth ballistic flight to avoid phase lag on 30 m/s strikes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.005", ClampMax = "0.10"))
	float AirborneBallHalfLifeSec = 0.02f;

	/** Smooth transition blend duration when switching camera view modes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.10", ClampMax = "1.50"))
	float ViewModeBlendSec = 0.85f;

	/** Spring half-life used while smoothly transitioning between user camera view modes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.08", ClampMax = "0.60"))
	float ViewModeSwitchHalfLifeSec = 0.18f;

	/** Spring half-life used when following a live airborne shot from a stationary striker (smooth, zero spike). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.15", ClampMax = "1.20"))
	float ShotFlightPositionHalfLifeSec = 0.24f;

	/** Spring half-life used when following an airborne puck-out started cleanly from keeper setup (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.04", ClampMax = "1.00"))
	float LongBallFlightPositionHalfLifeSec = 0.055f;

	/** Exponential half-life ramping flight-tracking stiffness in/out so position spring never steps abruptly (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.04", ClampMax = "1.00"))
	float FlightTrackRampHalfLifeSec = 0.06f;

	/** Smooth transition blend duration between director play modes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.10", ClampMax = "1.00"))
	float DirectorModeBlendSec = 0.35f;

	/** Half-life ramping ball-priority fallback in when active player and ball exceed live 55 deg FOV (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.02", ClampMax = "0.50"))
	float BallPriorityEnterHalfLifeSec = 0.045f;

	/** Ball-to-striker spread where shot/puck-out flight smoothly begins handing focus priority to the ball (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	float BallPriorityFlightStartSpreadCm = 100.f;

	/** Ball-to-striker spread where shot/puck-out flight completes smooth handoff to ball/landing/posts (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "400.0", ClampMax = "4000.0"))
	float BallPriorityFlightFullSpreadCm = 700.f;

	/** Maximum downfield planar lead ahead of the ball during an airborne puck-out so the sliotar stays centered (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "150.0", ClampMax = "1200.0"))
	float PuckOutFlightLeadCapCm = 620.f;

	/** Distance from goal line where live shots begin smoothly blending goal posts into framing (cm; 42 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "1500.0", ClampMax = "6000.0"))
	float ShotPostApproachStartDistCm = 4200.f;

	/** Distance from goal line where live shots reach full upright framing weight (cm; 16 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "500.0", ClampMax = "3000.0"))
	float ShotPostApproachFullDistCm = 1600.f;

	/** Maximum focus blend weight toward the goal-post midpoint on approaching shots (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "0.80"))
	float ShotPostFocusBlend = 0.46f;

	/** Minimum and maximum look-target height above pitch across live framing modes (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "40.0", ClampMax = "250.0"))
	float LookTargetMinZCm = 85.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "400.0", ClampMax = "2000.0"))
	float LookTargetMaxZCm = 1450.f;

	/** Filtered player speed thresholds distinguishing a stationary striker from a running chaser (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "20.0", ClampMax = "200.0"))
	float StationaryStrikerMinSpeedCmS = 80.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "100.0", ClampMax = "500.0"))
	float StationaryStrikerMaxSpeedCmS = 220.f;

	/** Degrees relative to GlobalMaxFovDeg where continuous live-pose ball priority starts and reaches 1.0. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "-10.0", ClampMax = "5.0"))
	float LiveFovFallbackStartMarginDeg = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "20.0"))
	float LiveFovFallbackFullMarginDeg = 6.f;

	/** Screen-edge margin inside which an approaching ball at max FOV smoothly activates ball priority (Phase 1.3). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.06", ClampMax = "0.25"))
	float LiveBallEdgePriorityMarginFrac = 0.095f;

	/** Pre-filter cascade scale relative to active position half-life (normal play vs fast flight tracking). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.05", ClampMax = "0.80"))
	float PreFilterHalfLifeScale = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "0.05", ClampMax = "0.50"))
	float FlightPreFilterHalfLifeScale = 0.16f;

	/** Single-frame ball displacement treated as a discontinuous bounce/reset impulse for substep clamping (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "150.0", ClampMax = "1000.0"))
	float BallDiscontinuousStepCm = 400.f;

	/** Only treat a single-frame ball teleport larger than this distance as a reset hard cut (cm; 12 m in one frame). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Smoothness", meta = (ClampMin = "600.0"))
	float HardCutTeleportDistanceCm = 1200.f;

	/** Forward downfield focus offset during puck-out setup so both keeper and outfield receivers are framed (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "4000.0"))
	float PuckOutSetupLeadCm = 700.f;

	// =========================================================================
	// 1.2.4 — Input Filtering & Look-Ahead (0.3 s half-life velocity filter)
	// =========================================================================
	/** Low-pass half-life applied to player and ball velocities before look-ahead / sprint gates (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.10", ClampMax = "0.80"))
	float VelocityFilterHalfLifeSec = 0.30f;

	/** Look-ahead lead time multiplied by filtered planar velocity (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.0", ClampMax = "1.50"))
	float LookAheadTimeSec = 0.45f;

	/** Maximum look-ahead offset distance (cm; 900 cm = 9 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	float LookAheadMaxCm = 900.f;

	/** Look-ahead multiplier applied smoothly while sprint framing is active. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.80", ClampMax = "1.80"))
	float SprintLookAheadScale = 1.20f;

	/** Half-life for smoothing look-ahead direction flips on turnovers or cuts (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.20", ClampMax = "1.50"))
	float LookAheadDirectionHalfLifeSec = 0.65f;

	/** Attacking goal direction bias blended into look-ahead direction (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LookAhead", meta = (ClampMin = "0.0", ClampMax = "0.60"))
	float LookAheadGoalBias = 0.22f;

	// =========================================================================
	// 1.2.5 — Hysteresis on Every Mode / State Switch (>= 0.5 s min dwell)
	// =========================================================================
	/** Minimum dwell time before any hysteretic state switch can flip back (seconds; spec >= 0.5 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "0.50", ClampMax = "2.00"))
	float MinHysteresisDwellSec = 0.55f;

	/** Filtered player speed above which sprint framing enters (cm/s; spec 6.5 m/s = 650 cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "400.0", ClampMax = "900.0"))
	float SprintEnterSpeedCmS = 650.f;

	/** Filtered player speed below which sprint framing exits (cm/s; spec 5.5 m/s = 550 cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "300.0", ClampMax = "800.0"))
	float SprintExitSpeedCmS = 550.f;

	/** Half-life for smoothing sprint framing blend (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "0.10", ClampMax = "1.00"))
	float SprintBlendHalfLifeSec = 0.35f;

	/** Filtered speed above which look-ahead enables (cm/s; 1.8 m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "50.0", ClampMax = "400.0"))
	float LookAheadEnterSpeedCmS = 180.f;

	/** Filtered speed below which look-ahead disables (cm/s; 1.1 m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "20.0", ClampMax = "300.0"))
	float LookAheadExitSpeedCmS = 110.f;

	/** Half-life for smoothing look-ahead enable/disable blend (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "0.10", ClampMax = "1.00"))
	float LookAheadEnableHalfLifeSec = 0.35f;

	/** Ball-to-player separation above which wide framing bias enters (cm; 18 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "500.0", ClampMax = "4000.0"))
	float WideFramingEnterSpreadCm = 1800.f;

	/** Ball-to-player separation below which wide framing bias exits (cm; 13 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "300.0", ClampMax = "3000.0"))
	float WideFramingExitSpreadCm = 1300.f;

	/** Half-life for smoothing wide framing bias blend (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "0.15", ClampMax = "1.20"))
	float WideFramingBlendHalfLifeSec = 0.45f;

	/** Possession turnover hysteresis dwell before committing contested pickup (seconds; >= 0.5 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Hysteresis", meta = (ClampMin = "0.50", ClampMax = "1.20"))
	float PossessionHysteresisSec = 0.50f;

	// =========================================================================
	// 1.2.7 — Central Dead Zone (~4 % screen width)
	// =========================================================================
	/** Central dead zone width fraction of screen width (spec: ~4% = 0.04). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadZone", meta = (ClampMin = "0.01", ClampMax = "0.15"))
	float DeadZoneWidthFrac = 0.04f;

	/** Central dead zone height fraction of screen height. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadZone", meta = (ClampMin = "0.01", ClampMax = "0.15"))
	float DeadZoneHeightFrac = 0.04f;

	/** Smooth feather band outside the dead zone before full focus tracking engages (screen fraction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadZone", meta = (ClampMin = "0.01", ClampMax = "0.15"))
	float DeadZoneFeatherFrac = 0.05f;

	/** Exponential half-life advancing DeadZonedFocus toward RawFocus when outside dead zone (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadZone", meta = (ClampMin = "0.04", ClampMax = "0.60"))
	float DeadZoneFocusHalfLifeSec = 0.10f;

	/** Edge margin inside which ball/player smoothly overrides the dead zone to guarantee safe framing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadZone", meta = (ClampMin = "0.08", ClampMax = "0.35"))
	float DeadZoneOverrideEdgeMarginFrac = 0.26f;

	// =========================================================================
	// 1.2.8 — Smooth Collision & Occlusion Spring
	// =========================================================================
	/** Spring half-life when pulling in / lifting camera to clear occlusion (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion", meta = (ClampMin = "0.08", ClampMax = "0.60"))
	float OcclusionPullInHalfLifeSec = 0.22f;

	/** Spring half-life when releasing camera back after occlusion clears (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion", meta = (ClampMin = "0.15", ClampMax = "1.20"))
	float OcclusionReleaseHalfLifeSec = 0.50f;

	/** Sphere sweep radius used to detect world-geometry occlusion (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion", meta = (ClampMin = "10.0", ClampMax = "80.0"))
	float OcclusionProbeRadiusCm = 28.f;

	/** Minimum camera height above pitch floor (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion", meta = (ClampMin = "80.0", ClampMax = "400.0"))
	float MinCameraHeightCm = 150.f;

	/** Near terrace canopy geometry bounds (cm) for analytical sightline clearance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion")
	float NearTerraceFrontYCm = 5680.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion")
	float NearTerraceBackYCm = 6480.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion")
	float NearTerraceFrontClearZCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion")
	float NearTerraceBackClearZCm = 750.f;

	/** Extra height clearance above the defending crossbar when behind own goal (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Occlusion", meta = (ClampMin = "15.0", ClampMax = "300.0"))
	float CrossbarClearMarginCm = 42.f;

	// =========================================================================
	// 1.3 — Framing Solver (Active Player + Ball + Predicted Landing Point)
	// =========================================================================
	/** Framing focus weight of the active player (spec: 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ActivePlayerWeight = 1.0f;

	/** Framing focus weight of the sliotar (spec: 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float BallWeight = 1.0f;

	/** Framing focus weight of predicted landing point while ball is in flight (spec: 0.8). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float LandingWeightFlightStart = 0.8f;

	/** Framing focus weight of predicted landing point during the final 1.5 s of flight (spec: 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float LandingWeightFlightEnd = 1.0f;

	/** Remaining flight time window over which landing weight ramps from 0.8 to 1.0 (spec: 1.5 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.2", ClampMax = "4.0"))
	float LandingWeightRampRemainingSec = 1.5f;

	/** Half-life ramping landing-point influence in when a strike is released (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float LandingLeadEnterHalfLifeSec = 0.22f;

	/** Half-life fading landing-point influence out after ball lands or is caught (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.08", ClampMax = "0.80"))
	float LandingLeadExitHalfLifeSec = 0.30f;

	/** Horizontal predicted travel above which a strike counts as a long strike for landing-zone lead (cm; 20 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "800.0", ClampMax = "5000.0"))
	float LongStrikeLeadDistanceCm = 2000.f;

	/** Extra focus bias toward predicted landing zone on long strikes (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LongStrikeLandingBias = 0.40f;

	/** Height above pitch considered airborne for live trajectory prediction fallback (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "60.0", ClampMax = "400.0"))
	float AirborneBallMinHeightCm = 150.f;

	/** Ball speed above which an airborne loose ball predicts landing (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float AirborneBallMinSpeedCmS = 500.f;

	/** Inner screen fraction targeted by the solver so spring lag never crosses the 85% hard safe frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.55", ClampMax = "0.84"))
	float SafeFrameTargetInnerFrac = 0.68f;

	/** Official inner screen fraction defining the safe frame (spec: 85% = 0.85). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.70", ClampMax = "0.95"))
	float SafeFrameHardInnerFrac = 0.85f;

	/** Maximum camera linear speed clamp (cm/s; spec: 25 m/s = 2500 cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "500.0", ClampMax = "4000.0"))
	float MaxCameraSpeedCmS = 2500.f;

	/** Maximum camera linear acceleration bound for normal co-directional follow (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "150.0", ClampMax = "8000.0"))
	float MaxCameraAccelCmS2 = 1600.f;

	/** Smooth acceleration cap applied when braking or crossing zero velocity so 60 fps reversals cannot jump across +-5 cm/s (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "150.0", ClampMax = "1200.0"))
	float TurnaroundAccelCmS2 = 520.f;

	/** Maximum co-directional forward acceleration allowed during a 25 m/s airborne puck-out launch (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "1000.0", ClampMax = "8000.0"))
	float PuckOutForwardAccelCmS2 = 5500.f;

	/** Maximum camera angular acceleration bound preventing whip spikes while tracking fast strikes (deg/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "10.0", ClampMax = "1200.0"))
	float MaxAngularAccelDegS2 = 520.f;

	/** Maximum FOV zoom-out rate clamp (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "5.0", ClampMax = "140.0"))
	float MaxZoomOutRateDegPerSec = 95.f;

	/** Maximum FOV zoom-in rate clamp (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "4.0", ClampMax = "60.0"))
	float MaxZoomInRateDegPerSec = 14.f;

	/** Maximum yaw rotation rate clamp (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "20.0", ClampMax = "180.0"))
	float MaxYawSpeedDegPerSec = 85.f;

	/** Maximum pitch rotation rate clamp (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "20.0", ClampMax = "140.0"))
	float MaxPitchSpeedDegPerSec = 60.f;

	/** Global minimum horizontal FOV across all live camera modes (deg; spec: 28 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "20.0", ClampMax = "40.0"))
	float GlobalMinFovDeg = 28.f;

	/** Global maximum horizontal FOV across all live camera modes (deg; spec: 55 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "40.0", ClampMax = "65.0"))
	float GlobalMaxFovDeg = 55.f;

	/** Vertical padding around active player center when computing framing bounds (cm; covers head & boots). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "50.0", ClampMax = "250.0"))
	float PlayerFramingHalfHeightCm = 132.f;

	/** Spatial padding around the ball when computing framing bounds (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "50.0", ClampMax = "500.0"))
	float BallFramingPaddingCm = 180.f;

	/** Aspect ratio above which ultrawide distance compensation smoothly applies. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "1.80", ClampMax = "2.50"))
	float UltrawideAspectThreshold = 1.90f;

	/** Minimum distance multiplier on 21:9+ viewports so players remain crisp. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "0.65", ClampMax = "1.0"))
	float UltrawideMinDistanceScale = 0.80f;

	// =========================================================================
	// User-Adjustable Camera Zoom / Depth (5 discrete presets: Very Close .. Very Wide)
	// =========================================================================
	/** Planar distance scale at the closest zoom depth preset (Very Close = -1.0; Normal = 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "0.55", ClampMax = "0.95"))
	float CameraZoomDistanceScaleMin = 0.76f;

	/** Planar distance scale at the widest zoom depth preset (Very Wide = +1.0; Normal = 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "1.05", ClampMax = "1.65"))
	float CameraZoomDistanceScaleMax = 1.32f;

	/** Fraction of distance scaling also applied to default camera height so pitch angle stays readable (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CameraZoomHeightScaleInfluence = 0.70f;

	/** Tight horizontal FOV offset at Very Close preset (degrees; still clamped to GlobalMinFovDeg = 28 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "-10.0", ClampMax = "0.0"))
	float CameraZoomFovOffsetMinDeg = -5.f;

	/** Wide horizontal FOV offset at Very Wide preset (degrees; still clamped to GlobalMaxFovDeg = 55 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "0.0", ClampMax = "14.0"))
	float CameraZoomFovOffsetMaxDeg = 7.f;

	/** Closest Broadcast distance outside touchline permitted when zoomed in to Very Close (cm; Normal stays >= 35 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "2200.0", ClampMax = "3500.0"))
	float CameraZoomBroadcastDistMinCm = 2800.f;

	/** Smooth exponential half-life blending user zoom depth changes (seconds; never a 1-frame snap). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ZoomDepth", meta = (ClampMin = "0.08", ClampMax = "1.00"))
	float CameraZoomBlendHalfLifeSec = 0.28f;

	// =========================================================================
	// 1.4 — Mode: Pro Angled (Default "northwest" angled view, players >= 9% H)
	// =========================================================================
	/** Diagonal yaw offset from pure side-on (-90 deg) toward attacking direction (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "15.0", ClampMax = "50.0"))
	float ProAngledYawOffsetDeg = 18.f;

	/** Reduced yaw offset blended in during an airborne puck-out so the camera runs parallel downfield with the ball centered (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "24.0"))
	float ProAngledPuckOutYawOffsetDeg = 2.f;

	/** Default tight planar distance from focus along the angled view ray (cm; 22.0 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "1400.0", ClampMax = "3600.0"))
	float ProAngledTightDistanceCm = 2200.f;

	/** Maximum planar pull-back distance at clamp limit when framing widely separated points (cm; 62 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "3000.0", ClampMax = "9000.0"))
	float ProAngledMaxDistanceCm = 6200.f;

	/** Default tight camera height above pitch (cm; 11.4 m — matches Phase 0 angled follow height). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "700.0", ClampMax = "2000.0"))
	float ProAngledTightHeightCm = 1140.f;

	/** Maximum camera elevation when raising to frame wide separations (cm; 22 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "1400.0", ClampMax = "3600.0"))
	float ProAngledMaxHeightCm = 2200.f;

	/** Default tight horizontal FOV in Pro Angled mode (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "28.0", ClampMax = "48.0"))
	float ProAngledTightFovDeg = 37.f;

	/** Required FOV threshold above which Pro Angled begins pulling the gantry back & raising elevation (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "32.0", ClampMax = "52.0"))
	float ProAngledPullTriggerFovDeg = 41.f;

	/** Extra planar distance smoothly added while sprint framing is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float ProAngledSprintDistanceAddCm = 100.f;

	/** Extra planar distance smoothly added while wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "1500.0"))
	float ProAngledWideBiasDistanceAddCm = 80.f;

	/** Longitudinal clamp on Pro Angled camera X (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "5000.0", ClampMax = "11000.0"))
	float ProAngledMaxXCm = 8800.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "-65.0", ClampMax = "-20.0"))
	float ProAngledMinPitchDeg = -52.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "-20.0", ClampMax = "25.0"))
	float ProAngledMaxPitchDeg = 18.f;

	// =========================================================================
	// 1.4 — Mode: Broadcast (Elevation 12-18 m, 35-50 m from touchline, 30-40 deg)
	// =========================================================================
	/** Minimum stand elevation (cm; spec: 12 m = 1200 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "1200.0", ClampMax = "1800.0"))
	float BroadcastMinElevationCm = 1200.f;

	/** Default stand elevation (cm; 13.2 m — matches pre-plan broadcast gantry height). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "1200.0", ClampMax = "1800.0"))
	float BroadcastDefaultElevationCm = 1320.f;

	/** Maximum stand elevation (cm; spec: 18 m = 1800 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "1200.0", ClampMax = "1800.0"))
	float BroadcastMaxElevationCm = 1800.f;

	/** Minimum distance outside the near touchline (cm; spec: 35 m = 3500 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "3500.0", ClampMax = "5000.0"))
	float BroadcastMinTouchlineDistCm = 3500.f;

	/** Default tight distance outside the near touchline (cm; 35 m closest spec distance for crisp player size). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "3500.0", ClampMax = "5000.0"))
	float BroadcastDefaultTouchlineDistCm = 3500.f;

	/** Maximum distance outside the near touchline (cm; spec: 50 m = 5000 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "3500.0", ClampMax = "5000.0"))
	float BroadcastMaxTouchlineDistCm = 5000.f;

	/** Normal Broadcast minimum FOV (deg; spec: 30 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "28.0", ClampMax = "40.0"))
	float BroadcastMinFovDeg = 30.f;

	/** Default tight Broadcast FOV (deg; tight telephoto inside 30-40 deg for crisp FIFA-like player size). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "30.0", ClampMax = "40.0"))
	float BroadcastDefaultFovDeg = 30.f;

	/** Normal Broadcast maximum FOV before solver pulls back or uses emergency wide range (deg; spec: 40 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "30.0", ClampMax = "55.0"))
	float BroadcastMaxFovDeg = 40.f;

	/** Maximum rail travel along the touchline X axis (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "5000.0", ClampMax = "9000.0"))
	float BroadcastRailMaxXCm = 7000.f;

	/** Extra touchline pullback smoothly added while sprint framing is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float BroadcastSprintDistanceAddCm = 120.f;

	/** Extra touchline pullback smoothly added while wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "1200.0"))
	float BroadcastWideBiasDistanceAddCm = 280.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "-55.0", ClampMax = "-15.0"))
	float BroadcastMinPitchDeg = -45.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "-15.0", ClampMax = "20.0"))
	float BroadcastMaxPitchDeg = 8.f;

	// =========================================================================
	// 1.4 — Mode: End-to-End (Behind attacking direction + landing-point lead)
	// =========================================================================
	/** Default tight setback behind the rearmost framed point along -Attack*X (cm; 17.5 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "1000.0", ClampMax = "3000.0"))
	float EndToEndTightBehindCm = 1750.f;

	/** Maximum setback behind the rearmost framed point when pulling back (cm; 48 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "2500.0", ClampMax = "8000.0"))
	float EndToEndMaxBehindCm = 4800.f;

	/** Default tight height above pitch (cm; 5.2 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "250.0", ClampMax = "1200.0"))
	float EndToEndTightHeightCm = 520.f;

	/** Maximum height when raising for long strikes or wide lateral spreads (cm; 21 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "1000.0", ClampMax = "3200.0"))
	float EndToEndMaxHeightCm = 2100.f;

	/** Default tight FOV in End-to-End mode (degrees; inside 28-55 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "28.0", ClampMax = "55.0"))
	float EndToEndTightFovDeg = 44.f;

	/** Lateral tracking factor along Y relative to focus (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.30", ClampMax = "1.0"))
	float EndToEndLateralFollowScale = 0.85f;

	/** Natural forward downfield look lead when in possession (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "3500.0"))
	float EndToEndForwardLookLeadCm = 1400.f;

	/** Reduced forward look lead when standing near own goal line so keeper boots clear the own crossbar (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float EndToEndNearOwnGoalLookLeadCm = 180.f;

	/** Distance from own goal line over which near-own-goal framing blends in (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float EndToEndNearOwnGoalFullCm = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "800.0", ClampMax = "3000.0"))
	float EndToEndNearOwnGoalStartCm = 1700.f;

	/** Symmetric player-ball spread range in Pro Angled mode before centering between them (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "50.0", ClampMax = "800.0"))
	float ProAngledSymSpreadStartCm = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "600.0", ClampMax = "3000.0"))
	float ProAngledSymSpreadFullCm = 1400.f;

	/** Maximum distance camera may sit behind the defending goal line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "200.0", ClampMax = "3000.0"))
	float EndToEndMaxBehindGoalCm = 510.f;

	/** Strength of landing-zone focus lead on long strikes in End-to-End view (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float EndToEndLandingLeadFraction = 0.65f;

	/** Extra behind-play setback smoothly added during sprint (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float EndToEndSprintDistanceAddCm = 220.f;

	/** Extra behind-play setback smoothly added when wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "1400.0"))
	float EndToEndWideBiasDistanceAddCm = 180.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "-60.0", ClampMax = "-15.0"))
	float EndToEndMinPitchDeg = -48.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "-10.0", ClampMax = "20.0"))
	float EndToEndMaxPitchDeg = 10.f;

	// =========================================================================
	// Phase 7 — Mode: Be a Pro (hybrid behind-and-above follow cam on the fixed hurler)
	// =========================================================================
	/** Camera height above the pitch at Normal zoom (cm; spec 4-6 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "300.0", ClampMax = "800.0"))
	float BeAProHeightCm = 500.f;

	/** Height band the zoom depth and the framing pull may use (cm; spec 4-6 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "200.0", ClampMax = "800.0"))
	float BeAProMinHeightCm = 400.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "300.0", ClampMax = "1000.0"))
	float BeAProMaxHeightCm = 600.f;

	/** Planar distance behind the pro at Normal zoom (cm; spec 7-10 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "1400.0"))
	float BeAProDistanceCm = 850.f;

	/** Distance band the zoom depth and the framing pull may use (cm; spec 7-10 m). The far end sits 0.4 m inside 10 m, so
	 *  the follow and orbit springs' overshoot on a sprint or a swing stays in the band. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "400.0", ClampMax = "1400.0"))
	float BeAProMinDistanceCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "1600.0"))
	float BeAProMaxDistanceCm = 960.f;

	/** Framing solver weight of the pro (spec 1.5; the other modes use ActivePlayerWeight 1.0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float BeAProPlayerWeight = 1.5f;

	/** Framing solver weight of the sliotar (spec 1.0), so the ball stays visible. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float BeAProBallWeight = 1.0f;

	/** Default horizontal FOV; the solver widens it (to GlobalMaxFovDeg) to keep the pro and the ball framed (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "28.0", ClampMax = "55.0"))
	float BeAProFovDeg = 46.f;

	/** Each degree of extra FOV the framing needs beyond BeAProFovDeg pulls the camera back and down, fully over this span (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "30.0"))
	float BeAProPullFovSpanDeg = 9.f;

	/** Inner screen fraction the Be a Pro solver aims for (the 85% hard safe frame leaves room for spring lag). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.55", ClampMax = "0.84"))
	float BeAProSafeFrameTargetInnerFrac = 0.72f;

	/** Heading: the camera sits behind the pro on the line toward the weighted focus once it is this far away (cm)... */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	float BeAProHeadingFocusMinCm = 60.f;

	/** ...fully at this distance (the focus is 0.4 of the way to the ball: a ball 1.5 m off starts the swing, 4 m off
	 *  completes it, so the sliotar is never left between the lens and the pro); closer in (the ball in his hand) it looks
	 *  up the pitch toward the attacking goal (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "4000.0"))
	float BeAProHeadingFocusFullCm = 160.f;

	/** Hybrid blend of the heading toward the focus (1) against the attacking direction (0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BeAProHeadingFocusBlend = 0.85f;

	/** The camera orbits round the pro to a new heading: half-life (s), top orbit rate (deg/s) and its acceleration
	 *  (deg/s^2), so a ball played past him swings the view round instead of cutting the lens across him. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "2.0"))
	float BeAProHeadingHalfLifeSec = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "360.0"))
	float BeAProMaxOrbitDegPerSec = 90.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "30.0", ClampMax = "2000.0"))
	float BeAProOrbitAccelDegS2 = 360.f;

	/** "Wide" play: the pro and the ball need more than the widest lens from where the camera is (the pair FOV runs from
	 *  max + Start to max + Full deg), or the orbit is far behind its heading (OrbitLag Start..Full deg). While it is wide
	 *  the camera uses its headroom: a faster orbit, the full 10 m pull and a faster follow. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "-20.0", ClampMax = "10.0"))
	float BeAProWidePairFovStartMarginDeg = -6.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "-10.0", ClampMax = "30.0"))
	float BeAProWidePairFovFullMarginDeg = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float BeAProWideOrbitLagStartDeg = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "180.0"))
	float BeAProWideOrbitLagFullDeg = 70.f;

	/** Half-life the wide state eases in and out with (s), so the headroom never steps. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "1.0"))
	float BeAProWideHalfLifeSec = 0.12f;

	/** Orbit half-life, rate and acceleration while wide (s, deg/s, deg/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "2.0"))
	float BeAProWideHeadingHalfLifeSec = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "720.0"))
	float BeAProWideOrbitDegPerSec = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "30.0", ClampMax = "5000.0"))
	float BeAProWideOrbitAccelDegS2 = 1200.f;

	/** Follow acceleration cap while wide (cm/s^2 per axis): the swing round the pro at the wide orbit rate. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "20000.0"))
	float BeAProWideMaxCameraAccelCmS2 = 6000.f;

	/** The wide acceleration cap also holds while the camera still moves this fast relative to the pro (cm/s, Start..Full),
	 *  so a fast swing can always brake where it should end instead of overshooting past the 10 m band. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "5000.0"))
	float BeAProWideAccelRelSpeedStartCmS = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "8000.0"))
	float BeAProWideAccelRelSpeedFullCmS = 1200.f;

	/** Pull-back distance while wide (cm; the spec's 10 m edge). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "1600.0"))
	float BeAProWideMaxDistanceCm = 1000.f;

	/** Half-life (s) of the soft leash that takes the lens back inside its max distance from the pro when the
	 *  follow springs trail a fast swing or a sprint. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "1.0"))
	float BeAProBandLeashHalfLifeSec = 0.08f;

	/** The leash only takes hold this far past the max distance (cm), so ordinary follow lag never feels it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "300.0"))
	float BeAProBandLeashSlackCm = 50.f;

	/** Cap on the orbit's tangential feed-forward lead (cm): a full lead at the wide orbit rate overshoots when it stops. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	float BeAProOrbitFeedForwardMaxCm = 250.f;

	/** Follow speed cap in Be a Pro (cm/s): a sprinting pro plus the orbit's swing round him. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "8000.0"))
	float BeAProMaxCameraSpeedCmS = 4000.f;

	/** Look-ahead scale in Be a Pro (0: the heading must not chase the pro's own running direction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BeAProLookAheadScale = 0.f;

	/** Dead band on the focus offset from the pro: it moves only once it is off by more than Min + Frac x offset (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "300.0"))
	float BeAProFocusDeadBandMinCm = 35.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "0.2"))
	float BeAProFocusDeadBandFrac = 0.035f;

	/** Feather over which the dead band releases (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "400.0"))
	float BeAProFocusFeatherCm = 60.f;

	/** Half-life the focus offset follows the play with (seconds), and while the sliotar is in the air. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "1.0"))
	float BeAProFocusHalfLifeSec = 0.20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float BeAProFocusFlightHalfLifeSec = 0.07f;

	/** Half-life of the switch between aiming at the held play and at the sliotar in flight (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float BeAProFlightAimHalfLifeSec = 0.06f;

	/** Lead room round a sliotar in flight: its vertical speed times this (seconds) pads its aim point, so the rotation
	 *  spring's lag behind a steep strike stays inside the frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float BeAProFlightLeadSec = 0.22f;

	/** Planar follow spring half-life (seconds) and its pre-filter scale. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "0.6"))
	float BeAProPositionHalfLifeSec = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.05", ClampMax = "0.8"))
	float BeAProPreFilterHalfLifeScale = 0.25f;

	/** Height spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.05", ClampMax = "2.0"))
	float BeAProHeightHalfLifeSec = 0.45f;

	/** Feed-forward of the pro's smoothed velocity over the follow lag, so the camera keeps its distance on the run (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.2"))
	float BeAProVelocityFeedforwardGain = 1.0f;

	/** Follow acceleration bound (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "12000.0"))
	float BeAProMaxCameraAccelCmS2 = 3000.f;

	/** Acceleration bound while an axis passes through zero speed, so 30 fps frames never jump across +-5 cm/s (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "50.0", ClampMax = "300.0"))
	float BeAProTurnaroundAccelCmS2 = 280.f;

	/** Speed band over which that zero-crossing bound phases out (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "5.0", ClampMax = "100.0"))
	float BeAProTurnaroundBandInnerCmS = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "250.0"))
	float BeAProTurnaroundBandOuterCmS = 40.f;

	/** Look-target and rotation half-lives (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.03", ClampMax = "0.8"))
	float BeAProLookHalfLifeSec = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.03", ClampMax = "0.8"))
	float BeAProRotationHalfLifeSec = 0.12f;

	/** Look-target and rotation half-life while the sliotar is in the air (seconds): a rising strike must not outrun the aim. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.3"))
	float BeAProFlightLookHalfLifeSec = 0.045f;

	/** Share of ball priority that only squeezes the pro's framing box down to his centre; the rest lets him leave the
	 *  frame for the play. Keeps him in shot under a high ball the full box cannot share the lens with. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.1", ClampMax = "0.9"))
	float BeAProBallPriorityCompressShare = 0.5f;

	/** Yaw rate bound while the heading swings round the pro to keep the ball in view (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "20.0", ClampMax = "240.0"))
	float BeAProMaxYawSpeedDegPerSec = 110.f;

	/** Half-life of the eased rate of the solved aim the lens is turned at ahead of its springs (seconds): short enough to
	 *  keep up with a pass across the frame, long enough to strip frame-to-frame noise from the rate. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float BeAProAimRateHalfLifeSec = 0.07f;

	/** Share of the solved aim yaw's rate fed forward (1 cancels the springs' ramp lag; 0 leaves the springs alone). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BeAProAimRateFeedForwardGain = 1.0f;

	/** Play too wide for the lens turns the yaw to it, but the pitch keeps the pro's height in while he and the play fit the
	 *  85% frame on the vertical at the widest lens; he is let go over this last margin of it (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.5", ClampMax = "15.0"))
	float BeAProVerticalKeepMarginDeg = 3.f;

	/** The pro never leaves the screen: the turn toward play too wide for the lens stops with him this fraction of the way
	 *  from the centre to the edge of the widest lens (0.85 is the safe frame, 1 the screen edge). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.5", ClampMax = "1.0"))
	float BeAProProScreenKeepFrac = 0.9f;

	/** ...and the lens opens to its widest over this much of that hold (deg), so the play gets every bit of room. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.1", ClampMax = "30.0"))
	float BeAProProScreenKeepFovRampDeg = 3.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "-70.0", ClampMax = "-10.0"))
	float BeAProMinPitchDeg = -42.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "-10.0", ClampMax = "35.0"))
	float BeAProMaxPitchDeg = 20.f;

	/** The look target (a direction carrier) sits this far beyond the pro along the heading (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "100.0", ClampMax = "3000.0"))
	float BeAProLookDepthPastProCm = 400.f;

	/** Framing points closer than this to the lens plane cannot be centred (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "20.0", ClampMax = "600.0"))
	float BeAProMinFitDepthCm = 150.f;

	/** Vertical half-extent and padding kept around the pro's centre (cm). He is 7-10 m away, so the far rigs' 132 cm
	 *  half-height would spend most of the lens on him and leave no room for a high ball. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "20.0", ClampMax = "200.0"))
	float BeAProPlayerFramingHalfHeightCm = 70.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "150.0"))
	float BeAProPlayerFramingPadCm = 25.f;

	/** Padding kept round the sliotar (cm); the far rigs' 180 cm is several degrees this close. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "300.0"))
	float BeAProBallFramingPaddingCm = 70.f;

	// =========================================================================
	// 1.5 — Replays (Fixed 60 Hz, Interpolated, Unified Springs, >= 2 s shots)
	// =========================================================================
	/** Fixed recording frequency for replay samples (Hz; spec: 60 Hz). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "30.0", ClampMax = "120.0"))
	float ReplayRecordHz = 60.f;

	/** Rolling replay history duration retained in the ring buffer (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "4.0", ClampMax = "30.0"))
	float ReplayBufferSeconds = 12.f;

	/** Default score replay playback duration (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "2.0", ClampMax = "12.0"))
	float ReplayDefaultDurationSec = 4.6f;

	/** Default slow-motion time scale for score replays. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.15", ClampMax = "1.0"))
	float ReplayDefaultTimeScale = 0.45f;

	/** Minimum duration of any replay camera shot before a strike/catch cut is permitted (seconds; spec: >= 2.0 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "2.0", ClampMax = "6.0"))
	float ReplayMinShotDurationSec = 2.0f;

	/** Central screen fraction inside which the primary replay subject must remain (spec: 60% = 0.60). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.40", ClampMax = "0.80"))
	float ReplayCentralFramingFrac = 0.60f;

	/** Inner target fraction for the replay framing solver so spring lag stays inside central 60%. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.30", ClampMax = "0.58"))
	float ReplaySolverFramingFrac = 0.40f;

	/** Minimum clearance between the replay lens and any character/official capsule (cm; spec: 150 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "150.0", ClampMax = "300.0"))
	float ReplayMinLensClearanceCm = 150.f;

	/** Smooth repulsion start buffer beyond ReplayMinLensClearanceCm so the spring clears smoothly without pops (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "40.0", ClampMax = "300.0"))
	float ReplayOcclusionRepulsionMarginCm = 180.f;

	/** Replay camera position critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.10", ClampMax = "2.50"))
	float ReplayCamPositionHalfLifeSec = 1.35f;

	/** Replay camera focus critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.04", ClampMax = "0.80"))
	float ReplayFocusHalfLifeSec = 0.055f;

	/** Replay camera rotation critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.05", ClampMax = "0.80"))
	float ReplayRotationHalfLifeSec = 0.105f;

	/** Replay camera FOV critically damped spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.06", ClampMax = "1.00"))
	float ReplayFovHalfLifeSec = 0.18f;

	/** Replay camera occlusion avoidance pull-in spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.08", ClampMax = "1.00"))
	float ReplayOcclusionPullInHalfLifeSec = 0.35f;

	/** Replay camera occlusion avoidance release spring half-life (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.15", ClampMax = "1.50"))
	float ReplayOcclusionReleaseHalfLifeSec = 0.65f;

	/** Maximum linear acceleration of the replay camera (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "150.0", ClampMax = "2400.0"))
	float ReplayMaxAccelCmS2 = 1200.f;

	/** Maximum angular acceleration of the replay camera (deg/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "10.0", ClampMax = "600.0"))
	float ReplayMaxAngularAccelDegS2 = 260.f;

	// Replay angle geometry (cm / deg)
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBroadcastElevationCm = 1420.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBroadcastTouchlineDistCm = 3500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBroadcastFovStartDeg = 38.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBroadcastFovEndDeg = 34.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackHeightGoalStartCm = 175.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackHeightGoalEndCm = 240.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackHeightPointStartCm = 195.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackHeightPointEndCm = 325.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackSideOffsetCm = 2450.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackFovStartDeg = 44.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayLowTrackFovEndDeg = 36.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalDepthStartCm = 760.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalDepthEndCm = 620.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalHeightGoalStartCm = 290.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalHeightGoalEndCm = 355.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalHeightPointStartCm = 380.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalHeightPointEndCm = 470.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalFovStartDeg = 46.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|Angles")
	float ReplayBehindGoalFovEndDeg = 39.f;

	// =========================================================================
	// Dead Ball Cine Rig Parameters (cm / mm / seconds)
	// =========================================================================
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallFreeBackCm = 680.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallFreeRightCm = 110.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallFreeUpCm = 265.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallFreeFocalLengthMm = 38.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallSixtyFiveFocalLengthMm = 44.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallSidelineBackCm = 640.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallSidelineUpCm = 285.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallSidelineFocalLengthMm = 34.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltyBackCm = 620.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltySideCm = 155.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltyUpCm = 240.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltyFocalLengthMm = 40.f;

	/** Downfield look-target lead distances & aim height for dead-ball ACineCameraActors (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallFreeLookLeadCm = 1400.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallSidelineLookLeadCm = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltyLookZCm = 155.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallBlendBackSec = 0.50f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "DeadBall")
	float DeadBallPenaltyBlendBackSec = 0.60f;
};
