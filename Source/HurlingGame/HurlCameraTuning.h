#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlCameraUserSettings.h"
#include "HurlCameraTuning.generated.h"

/**
 * PT P8a: one closeness preset of a match camera, a coupled lens distance, height, field of view and pitch, so every stop
 * is a whole look rather than a scale on one value. D-pad Up steps to the closer preset, Down to the wider one.
 */
USTRUCT(BlueprintType)
struct FHurlCameraClosenessPreset
{
	GENERATED_BODY()

	/** Shown in the pause menu and the camera badge. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	FString Name;

	/** Broadcast: beyond the near touchline; End-to-End: behind the rearmost framed point; Pro Angled: along the diagonal
	 *  from the focus; Pro: behind the pro (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float DistanceCm = 0.f;

	/** Lens height above the pitch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float HeightCm = 0.f;

	/** Horizontal field of view the framing widens from (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float FovDeg = 0.f;

	/** The look's nominal pitch (End-to-End aims its lead from it) and the band the aim is held in (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float PitchDeg = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float MinPitchDeg = -45.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness")
	float MaxPitchDeg = 8.f;
};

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

	/** PT P8a: the camera's closeness preset (Index clamps to 0 = closest .. UHurlCameraUserSettings::PresetCount - 1). */
	const FHurlCameraClosenessPreset& GetClosenessPreset(EHurlingCameraView View, int32 Index) const;
	const TArray<FHurlCameraClosenessPreset>& GetClosenessPresets(EHurlingCameraView View) const;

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

	/** Global minimum horizontal FOV across all live camera modes (deg). Phase 1 held 28 deg; PT P8a lowers it for Broadcast's
	 *  tele presets (Close 25 deg, Very Close 20 deg), which zoom the lens like a TV gantry instead of moving it in. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "FramingSolver", meta = (ClampMin = "15.0", ClampMax = "40.0"))
	float GlobalMinFovDeg = 20.f;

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
	// PT P8a — Closeness presets (5 per camera, D-pad Up/Down) and switching
	// =========================================================================
	/** A closeness change glides the shown lens from the old preset's pose to the new one on a critically damped spring that
	 *  is halfway there after this long (seconds): crisp, never a one-frame pop. Changing camera is an instant cut. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.03", ClampMax = "0.60"))
	float ClosenessBlendHalfLifeSec = 0.12f;

	/** Long strikes (Broadcast and End-to-End): while the sliotar is in the air the lens may widen but never narrows (no
	 *  zoom pumping as the striker, the ball and the landing spot move through the frame). It holds this long after the
	 *  ball comes down (seconds)... */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikeFovHoldAfterFlightSec = 0.15f;

	/** ...then returns to the preset on this half-life (seconds) and zoom-in rate cap (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float StrikeFovReleaseHalfLifeSec = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "5.0", ClampMax = "120.0"))
	float StrikeFovReleaseRateDegPerSec = 60.f;

	/** The quick post-strike return ends once the lens is within this many degrees of the preset FOV, or after
	 *  StrikeFovReleaseMaxSec, whichever comes first; the everyday zoom-in takes over from there. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.0", ClampMax = "5.0"))
	float StrikeFovReleaseDoneDeg = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.2", ClampMax = "5.0"))
	float StrikeFovReleaseMaxSec = 2.0f;

	/** Long strikes to a team-mate (Broadcast and End-to-End): while the follow glides from the striker to the receiver,
	 *  the sliotar takes this share of the player's pull on the focus (0..1), easing in and out on this half-life (s), so the
	 *  camera stays with the catch instead of being dragged back up the field by the glide. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikeLeadPlayerFade = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.05", ClampMax = "2.0"))
	float StrikeLeadHalfLifeSec = 0.12f;

	/** A player switch within this long (s) of the end of a long strike's flight counts as the hand-off to the receiver. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Closeness", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float StrikeLeadHoldAfterFlightSec = 0.5f;

	// =========================================================================
	// 1.4 — Mode: Pro Angled	// =========================================================================
	// 1.4 — Mode: Pro Angled (Default "northwest" angled view, players >= 9% H)
	// =========================================================================
	/** Diagonal yaw offset from pure side-on (-90 deg) toward attacking direction (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "15.0", ClampMax = "50.0"))
	float ProAngledYawOffsetDeg = 18.f;

	/** Reduced yaw offset blended in during an airborne puck-out so the camera runs parallel downfield with the ball centered (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "24.0"))
	float ProAngledPuckOutYawOffsetDeg = 2.f;

	/** PT P8a closeness presets (planar distance along the diagonal, height, FOV, pitch band); Normal is the Phase 1 view. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled")
	TArray<FHurlCameraClosenessPreset> ProAngledPresets;

	/** Maximum planar pull-back distance at clamp limit when framing widely separated points (cm; 62 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "3000.0", ClampMax = "9000.0"))
	float ProAngledMaxDistanceCm = 6200.f;

	/** Maximum camera elevation when raising to frame wide separations (cm; 22 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "1400.0", ClampMax = "3600.0"))
	float ProAngledMaxHeightCm = 2200.f;

	/** The gantry starts pulling back once the framing needs this much more than the preset's FOV (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "20.0"))
	float ProAngledPullTriggerMarginDeg = 4.f;

	/** Extra planar distance smoothly added while sprint framing is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float ProAngledSprintDistanceAddCm = 100.f;

	/** Extra planar distance smoothly added while wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "1500.0"))
	float ProAngledWideBiasDistanceAddCm = 80.f;

	/** Longitudinal clamp on Pro Angled camera X (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "5000.0", ClampMax = "11000.0"))
	float ProAngledMaxXCm = 8800.f;

	/** fix-visual-qa-1 V2: the closeness presets keep their order and spacing whatever the play (the owner's bars: each step
	 *  >= 1.2x the controlled hurler's on-screen height, Very Close >= 2.5x Very Wide). The widest preset frames the play
	 *  as before; each closer one may widen to keep the sliotar only while it shows the hurler at least HoldStepRatio times
	 *  as tall as the next wider preset does in the same play (Very Close also HoldSpanRatio times Very Wide). A sliotar that
	 *  then does not fit gets the BALL edge arrow. The ratios carry a margin over the bars; 0 turns the hold off. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ProAngledHoldStepRatio = 1.24f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float ProAngledHoldSpanRatio = 2.58f;

	/** The hold eases in and out over this long when the hurler goes off or comes back onto the ball (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.05", ClampMax = "3.0"))
	float ProAngledHoldBlendSec = 0.5f;

	/** A loose sliotar he played last stays "his" (no hold) while it is within this of him, or for OwnLooseGraceSec after
	 *  it went loose (his own clearance landing and the scramble for it), cm and s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "6000.0"))
	float ProAngledOwnBallRangeCm = 1500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float ProAngledOwnLooseGraceSec = 2.0f;

	/** Phase 1.3: the hold hands over to the extreme-separation fallback (the sliotar framed, the hurler's arrow) between
	 *  these hurler-to-sliotar separations (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "1000.0", ClampMax = "20000.0"))
	float ProAngledHoldExtremeStartCm = 6000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "1000.0", ClampMax = "20000.0"))
	float ProAngledHoldExtremeFullCm = 8000.f;

	/** fix-visual-qa-1 V3: the Pro Angled lens keeps its sightline to the controlled hurler this far clear of the goalposts and
	 *  crossbar, and stays this far outside the posts and the net (the stadium meshes have no collision; the goal nets'
	 *  ball collision is not a camera obstacle for this view, cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "300.0"))
	float ProAngledGoalFrameClearCm = 45.f;

	/** The goal net's depth behind the goal line for the analytical clearance (cm; AHurlingPitch::BuildNets uses 2 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|ProAngled", meta = (ClampMin = "0.0", ClampMax = "600.0"))
	float ProAngledGoalNetDepthCm = 214.f;


	// =========================================================================
	// 1.4 — Mode: Broadcast (side-on gantry beyond the near touchline; PT P8a closeness presets)
	// =========================================================================
	/** Closeness presets (distance beyond the near touchline, elevation, FOV, pitch band). Closeness is mainly the lens, as on
	 *  a TV gantry: Very Close 26 m / 12 m / 20 deg to Very Wide 43 m / 24 m / 45 deg; Normal is the Phase 1 view. Play too
	 *  wide for the preset widens the lens (to GlobalMaxFovDeg) with the gantry held, then hands priority to the sliotar. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast")
	TArray<FHurlCameraClosenessPreset> BroadcastPresets;

	/** The gantry lifts at most this far above the preset's elevation to see over the near terrace (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "1500.0"))
	float BroadcastClearanceLiftCm = 600.f;

	/** PT P8a: the side-on yaw lock relaxes while the gantry is still this far behind its spot on the rail (Start..Full, cm),
	 *  so after a long strike the lens pans to the play at once instead of holding wide until the rail arrives. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "5000.0"))
	float BroadcastRailLagPanStartCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "1.0", ClampMax = "8000.0"))
	float BroadcastRailLagPanFullCm = 2400.f;

	/** Maximum rail travel along the touchline X axis (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "5000.0", ClampMax = "9000.0"))
	float BroadcastRailMaxXCm = 7000.f;

	/** Extra touchline pullback smoothly added while sprint framing is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float BroadcastSprintDistanceAddCm = 120.f;

	/** Extra touchline pullback smoothly added while wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|Broadcast", meta = (ClampMin = "0.0", ClampMax = "1200.0"))
	float BroadcastWideBiasDistanceAddCm = 280.f;

	// =========================================================================
	// 1.4 — Mode: End-to-End (Behind attacking direction + landing-point lead)
	// =========================================================================
	/** PT P8a closeness presets ("NFL top to bottom"): setback behind the rearmost framed point, height, FOV and the pitch the
	 *  forward look lead is aimed from (Close 14 m / 7 m .. High 37 m / 26 m). Standard (the default) is the Madden look. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd")
	TArray<FHurlCameraClosenessPreset> EndToEndPresets;

	/** Wide play pulls the lens back and up from the preset by up to these (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "6000.0"))
	float EndToEndPullBehindAddCm = 3050.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "3000.0"))
	float EndToEndPullHeightAddCm = 1580.f;

	/** The lens starts pulling back once the framing needs this much more than the preset's FOV (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "20.0"))
	float EndToEndPullTriggerMarginDeg = 4.f;

	/** Acceleration bound while an axis passes through zero speed (cm/s^2). The End-to-End presets trade setback against
	 *  height as the spread changes, so the long axis can turn round mid-play; like Be a Pro, 30 fps frames never jump across
	 *  +-5 cm/s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "50.0", ClampMax = "1200.0"))
	float EndToEndTurnaroundAccelCmS2 = 280.f;

	/** Lateral tracking factor along Y relative to focus (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.30", ClampMax = "1.0"))
	float EndToEndLateralFollowScale = 0.85f;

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

	/** Maximum distance a low lens may sit behind the defending goal line (cm): pitch-side of the backstop net. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "200.0", ClampMax = "3000.0"))
	float EndToEndMaxBehindGoalCm = 510.f;

	/** The allowance grows with the preset's height: a lens high enough to clear the backstop net (its top plus
	 *  StadiumClearMarginCm) may sit up to EndToEndHighBehindGoalCm behind the line, over the end terrace, fully once it is
	 *  EndToEndBehindGoalHeightRampCm higher still (cm). The analytical stadium clearance keeps every sightline clear. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "200.0", ClampMax = "3000.0"))
	float EndToEndHighBehindGoalCm = 2000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "100.0", ClampMax = "3000.0"))
	float EndToEndBehindGoalHeightRampCm = 900.f;

	/** Strength of landing-zone focus lead on long strikes in End-to-End view (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float EndToEndLandingLeadFraction = 0.65f;

	/** Extra behind-play setback smoothly added during sprint (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float EndToEndSprintDistanceAddCm = 220.f;

	/** Extra behind-play setback smoothly added when wide framing hysteresis is active (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|EndToEnd", meta = (ClampMin = "0.0", ClampMax = "1400.0"))
	float EndToEndWideBiasDistanceAddCm = 180.f;


	// =========================================================================
	// PT P8b — Mode: Pro (FIFA-style Be a Pro camera behind the controlled hurler, facing the opposition goal)
	// =========================================================================
	/** Closeness presets: distance behind and height above the pro, FOV and pitch band (Normal is BeAProDistanceCm /
	 *  BeAProHeightCm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro")
	TArray<FHurlCameraClosenessPreset> ProPresets;

	/** Normal preset's height above the pitch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "300.0", ClampMax = "800.0"))
	float BeAProHeightCm = 500.f;

	/** Normal preset's planar distance behind the pro (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "1400.0"))
	float BeAProDistanceCm = 850.f;

	/** Swing: the lens faces the attacking goal and turns at most this far toward the play (deg). No orbit. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "60.0"))
	float ProSwingMaxDeg = 35.f;

	/** Share of the sliotar's bearing from the pro (relative to the attacking direction) the swing follows. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ProSwingBallWeight = 0.6f;

	/** The ball's bearing drives the swing once it is this far from the pro, fully at Full (cm): a ball in his hand or at
	 *  his feet never jitters the view. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "3000.0"))
	float ProSwingBallMinCm = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "6000.0"))
	float ProSwingBallFullCm = 1500.f;

	/** A ball behind the pro (bearing this far off the attacking direction, Start..End deg) fades out of the swing, so the
	 *  view never flips side to side as it crosses behind him; the arrow and radar carry it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "30.0", ClampMax = "180.0"))
	float ProSwingBehindStartDeg = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "30.0", ClampMax = "180.0"))
	float ProSwingBehindEndDeg = 160.f;

	/** On the wings the view leans in toward the opposition goal mouth: this share of its bearing, fading in between Start
	 *  and Full off the centre line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ProGoalBiasWeight = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "4250.0"))
	float ProGoalBiasStartYCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "4250.0"))
	float ProGoalBiasFullYCm = 3200.f;

	/** Swing "Speed": the heading spring reaches halfway to a new swing in this time (s), at most this fast (deg/s) and with
	 *  this acceleration (deg/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.05", ClampMax = "2.0"))
	float ProSwingHalfLifeSec = 0.45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "5.0", ClampMax = "240.0"))
	float ProSwingMaxRateDegS = 45.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "3000.0"))
	float ProSwingAccelDegS2 = 400.f;

	/** The lens's own rotation spring (s) and its yaw rate cap (deg/s), the cap the Pro camera never turns faster than
	 *  outside ball focus. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float ProAimHalfLifeSec = 0.06f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "240.0"))
	float ProMaxYawRateDegS = 55.f;

	/** The lens's tilt spring (s), rate (deg/s) and acceleration (deg/s^2): quicker than the turn, so a sprint at the lens
	 *  never runs the pro off the bottom of the frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float ProTiltHalfLifeSec = 0.035f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "360.0"))
	float ProMaxTiltRateDegS = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "100.0", ClampMax = "6000.0"))
	float ProTiltAccelDegS2 = 1500.f;

	/** Ball focus (R3 held, Pro camera only): the view swings toward the sliotar's bearing, capped this far off the
	 *  attacking direction (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "120.0"))
	float ProBallFocusMaxDeg = 70.f;

	/** Ball focus follows the sliotar's bearing once it is this far from the pro, fully at ProSwingBallMinCm (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "3000.0"))
	float ProBallFocusMinCm = 150.f;

	/** Focus blend in / out: time to halfway (s); out is the return on release (about 0.4 s to settle). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "1.0"))
	float ProBallFocusInHalfLifeSec = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "1.0"))
	float ProBallFocusOutHalfLifeSec = 0.10f;

	/** While focusing, the heading and lens use these instead: time to halfway (s), rate (deg/s), acceleration (deg/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "1.0"))
	float ProBallFocusSwingHalfLifeSec = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "720.0"))
	float ProBallFocusMaxRateDegS = 240.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "6000.0"))
	float ProBallFocusAccelDegS2 = 2400.f;

	/** Tilt: the pro's centre sits this far down the screen (0 top .. 1 bottom; 0.67 = a third up from the bottom), and his
	 *  feet never lower than FeetMax. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.5", ClampMax = "0.85"))
	float ProScreenY = 0.67f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.6", ClampMax = "1.0"))
	float ProFeetMaxScreenY = 0.96f;

	/** A sliotar high in front of the pro tilts the lens up to keep it this far below the top of the screen (within the
	 *  feet cap). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "0.4"))
	float ProBallTopScreenY = 0.08f;

	/** ...fading out as the sliotar leaves the lens sideways, from this fraction of the half-width to its edge. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ProBallTiltEdgeFrac = 0.8f;

	/** The lens turns off the heading only as far as keeps the pro inside this fraction of the half-width. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.3", ClampMax = "0.95"))
	float ProKeepOnScreenFrac = 0.7f;

	/** The pro's own long strike: for up to RelaxSec while it is in the air the framing relaxes (feet up to FeetScreenY,
	 *  the lens FovAddDeg wider, tilted up), blending in and out with BlendHalfLifeSec, so the arc is visible. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "5.0"))
	float ProStrikeRelaxSec = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.6", ClampMax = "1.0"))
	float ProStrikeRelaxFeetScreenY = 0.92f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "15.0"))
	float ProStrikeRelaxFovAddDeg = 5.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.02", ClampMax = "1.0"))
	float ProStrikeRelaxBlendHalfLifeSec = 0.20f;

	/** A strike counts as the pro's own long strike once its predicted carry is at least this (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "15000.0"))
	float ProStrikeRelaxMinCarryCm = 3500.f;

	/** Tracking back: the pro running toward the lens pushes it back by his closing speed times this (s), and the follow's
	 *  target keeps him at least MinDistanceFrac of the preset's distance in front of it. A last-resort leash takes the lens
	 *  back if he still gets inside LeashDistanceFrac of it (at this half-life, s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.5"))
	float ProBackpedalLeadSec = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.3", ClampMax = "1.0"))
	float ProMinDistanceFrac = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.2", ClampMax = "1.0"))
	float ProLeashDistanceFrac = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.01", ClampMax = "0.5"))
	float ProMinDistanceHalfLifeSec = 0.08f;

	/** Own goal: the lens never goes more than MaxBehindGoalCm behind a goal line (0: never; anything behind the line looks
	 *  through the net's side at play in front of the mouth, and the ball-stop net is 6.25 m back) and, in front of the goal
	 *  mouth (the posts plus GoalMouthMarginCm, feathered over GoalMouthFeatherCm), stays GoalMouthClearCm in field of the
	 *  line. It pulls in toward the pro to stay there, lowering with the distance (never below MinPullInHeightCm); closer
	 *  than MinPullInDistCm it steps out sideways, toward the touchline on his side (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float ProMaxBehindGoalCm = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float ProGoalMouthClearCm = 50.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float ProGoalMouthMarginCm = 150.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "800.0"))
	float ProGoalMouthFeatherCm = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "50.0", ClampMax = "800.0"))
	float ProMinPullInDistCm = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "150.0", ClampMax = "800.0"))
	float ProMinPullInHeightCm = 300.f;

	/** The aim ignores the pro's bearing (and a sliotar's tilt) closer to the lens than this on the ground (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "300.0"))
	float ProMinAimDepthCm = 62.5f;

	/** The lens stays within this of a touchline (cm; the near terrace front is 14 m out). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1400.0"))
	float ProMaxBeyondTouchlineCm = 600.f;

	/** Team play: a switch to a hurler further than this from the last one is a hard cut; closer ones blend (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "10000.0"))
	float ProSwitchCutDistanceCm = 2500.f;

	/** The BALL edge arrow is up once the sliotar is within this fraction of the screen's edge or beyond it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "0.2"))
	float ProBallArrowEdgeFrac = 0.02f;

	/** Arrival ring for a pass to the controlled hurler from off screen: the catch point at this height on the sliotar's
	 *  predicted flight (cm), drawn shrinking from Max to Min radius (cm) as the catch nears; a ball this low has bounced. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "50.0", ClampMax = "250.0"))
	float ProArrivalCatchHeightCm = 140.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "500.0"))
	float ProArrivalRingMinRadiusCm = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "1000.0"))
	float ProArrivalRingMaxRadiusCm = 260.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "100.0"))
	float ProArrivalBounceZCm = 15.f;

	/** Cap on the swing's tangential feed-forward lead (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	float BeAProOrbitFeedForwardMaxCm = 250.f;

	/** Follow speed cap (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "8000.0"))
	float BeAProMaxCameraSpeedCmS = 4000.f;

	/** Look-ahead scale (0: the view never chases the pro's own running direction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BeAProLookAheadScale = 0.f;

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

	/** ...rising to CatchUpAccel while the lens moves this fast relative to the pro (Start..Full, cm/s), so a sprint cut back
	 *  at the lens can always be braked for (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "500.0", ClampMax = "20000.0"))
	float ProCatchUpAccelCmS2 = 6000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "5000.0"))
	float ProCatchUpRelSpeedStartCmS = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "1.0", ClampMax = "8000.0"))
	float ProCatchUpRelSpeedFullCmS = 1200.f;

	/** Acceleration bound while an axis passes through zero speed, so 30 fps frames never jump across +-5 cm/s (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "50.0", ClampMax = "300.0"))
	float BeAProTurnaroundAccelCmS2 = 280.f;

	/** Speed band over which that zero-crossing bound phases out (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "5.0", ClampMax = "100.0"))
	float BeAProTurnaroundBandInnerCmS = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "10.0", ClampMax = "250.0"))
	float BeAProTurnaroundBandOuterCmS = 40.f;

	/** The look target (a direction carrier) sits this far beyond the pro along the aim (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "100.0", ClampMax = "3000.0"))
	float BeAProLookDepthPastProCm = 400.f;

	/** Vertical half-extent and padding kept round the pro's centre by the shared framing solve (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "20.0", ClampMax = "200.0"))
	float BeAProPlayerFramingHalfHeightCm = 70.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "150.0"))
	float BeAProPlayerFramingPadCm = 25.f;

	/** Padding kept round the sliotar by the shared framing solve (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes|BeAPro", meta = (ClampMin = "0.0", ClampMax = "300.0"))
	float BeAProBallFramingPaddingCm = 70.f;

	// =========================================================================
	// PT P8a — Stadium bounds for analytical camera clearance (Content/Ashfield/Data/stadium_layout.json; the stadium
	// meshes have no collision, so sweeps cannot keep a lens out of them). Mirrored at both ends unless noted (cm).
	// =========================================================================
	/** Ball-stop net behind each goal: plane at |X|, half-width along Y and top. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float BackstopXCm = 7875.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float BackstopHalfWidthCm = 1230.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float BackstopTopZCm = 905.f;

	/** End terrace: front wall (with its fence top), back (with its fence top) and half-width along Y. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float EndTerraceFrontXCm = 8500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float EndTerraceFrontTopZCm = 350.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float EndTerraceBackXCm = 10140.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float EndTerraceTopZCm = 720.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float EndTerraceHalfWidthCm = 5450.f;

	/** Scoreboard over the +X end terrace only: front face, back, half-width and top (canopy). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float ScoreboardFrontXCm = 10212.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float ScoreboardBackXCm = 10370.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float ScoreboardHalfWidthCm = 510.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium")
	float ScoreboardTopZCm = 1114.f;

	/** Clearance kept above every stadium edge a lens or its sightline passes (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float StadiumClearMarginCm = 100.f;

	/** Sightline clearance fades out this far beyond an edge's side (cm), so a lens never steps in height. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stadium", meta = (ClampMin = "10.0", ClampMax = "1500.0"))
	float StadiumClearFeatherCm = 450.f;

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
	// PT P8c — Striker's-eye replay (a score's opening shot, from behind the scorer facing the goal)
	// =========================================================================
	/** Recorded history shown before the scorer's contact (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.3", ClampMax = "2.0"))
	float StrikerViewLeadSec = 0.8f;

	/** Recorded history shown after the goal-line crossing; the score replay starts this long after the crossing (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "1.5"))
	float StrikerViewTailSec = 0.5f;

	/** Real-time guard: a queued score replay starts this long after the tail even if the tail was not recorded (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikerViewPendingGraceSec = 0.25f;

	/** Playback speed of a striker's-eye score replay (1 = real time); one constant per replay. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.2", ClampMax = "1.0"))
	float StrikerViewTimeScale = 0.8f;

	/** A short score (13 m goal) is slowed so its replay lasts at least this long (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "2.0", ClampMax = "6.0"))
	float StrikerViewMinPlaybackSec = 2.4f;

	/** A long score (90 m point) is sped up, at most to StrikerViewMaxTimeScale, so its replay lasts at most this long (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "3.0", ClampMax = "12.0"))
	float StrikerViewMaxPlaybackSec = 6.5f;

	/** Fastest playback speed a long score may be sped up to. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.5", ClampMax = "1.5"))
	float StrikerViewMaxTimeScale = 1.0f;

	/** Lens distance behind the scorer along the launch direction (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "250.0", ClampMax = "700.0"))
	float StrikerViewDistanceCm = 420.f;

	/** Lens height above the pitch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "150.0", ClampMax = "300.0"))
	float StrikerViewHeightCm = 210.f;

	/** Lens offset over the scorer's shoulder, square to the launch direction (cm). Left by default, away from the swing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "200.0"))
	float StrikerViewShoulderOffsetCm = 70.f;

	/** The launch direction is the ball's horizontal travel over this long after contact (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.03", ClampMax = "0.5"))
	float StrikerViewLaunchDirSampleSec = 0.12f;

	/** A flight that turns more than this between recorded samples was deflected (post, hurley, parry): no striker's view (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "5.0", ClampMax = "90.0"))
	float StrikerViewDeflectionTurnDeg = 30.f;

	/** Below this horizontal speed a recorded step has no reliable direction for the deflection check (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "50.0", ClampMax = "2000.0"))
	float StrikerViewDeflectionMinSpeedCmS = 400.f;

	/** If the scorer's snapshot nearest contact has no skill overlay, the nearest one up to this long before contact decides
	 *  whether the strike was weak-side (a left Strike overlay puts the lens on the right shoulder) (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float StrikerViewWeakSideWindowSec = 0.1f;

	/** Before contact the lens dollies behind the scorer's run; it eases to a stop over this long and is planted from contact (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.1", ClampMax = "1.5"))
	float StrikerViewDollyEaseSec = 0.45f;

	/** Centred (zero-lag) smoothing of the dolly path (Gaussian sigma, seconds of recording). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.02", ClampMax = "0.5"))
	float StrikerViewPathSmoothingSec = 0.12f;

	/** Centred (zero-lag) smoothing of the lens tilt and pan through the launch, apex and posts (Gaussian sigma, seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.04", ClampMax = "0.5"))
	float StrikerViewAimSmoothingSec = 0.14f;

	/** Centred smoothing of the lens FOV (Gaussian sigma, seconds); the required FOV is widened over 2.5 sigma first. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.04", ClampMax = "0.6"))
	float StrikerViewFovSmoothingSec = 0.18f;

	/** Share of the aim taken by the posts (0 = the ball, 1 = the posts) through the run-up and flight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "0.6"))
	float StrikerViewGoalBias = 0.15f;

	/** Share of the aim taken by the posts at the crossing and through the tail. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "0.9"))
	float StrikerViewEndPostsBias = 0.45f;

	/** The aim blends from StrikerViewGoalBias to StrikerViewEndPostsBias over this long before the crossing (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.2", ClampMax = "3.0"))
	float StrikerViewPostsBlendSec = 1.0f;

	/** Goal target: the middle of the goal mouth, below the crossbar (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "30.0", ClampMax = "240.0"))
	float StrikerViewGoalTargetHeightCm = 125.f;

	/** Point target: above the crossbar, up the posts (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "260.0", ClampMax = "1300.0"))
	float StrikerViewPointTargetHeightCm = 600.f;

	/** Base lens FOV at the start of the shot (horizontal degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "30.0", ClampMax = "55.0"))
	float StrikerViewFovStartDeg = 50.f;

	/** Base lens FOV at the crossing: it narrows slowly into the posts over StrikerViewPostsBlendSec (horizontal degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "30.0", ClampMax = "55.0"))
	float StrikerViewFovEndDeg = 44.f;

	/** Narrowest lens (horizontal degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "30.0", ClampMax = "55.0"))
	float StrikerViewMinFovDeg = 40.f;

	/** Widest lens (horizontal degrees; never above GlobalMaxFovDeg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "30.0", ClampMax = "55.0"))
	float StrikerViewMaxFovDeg = 55.f;

	/** The lens widens so the ball, the scorer at contact and the posts at the end sit inside this share of the half-frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.4", ClampMax = "0.85"))
	float StrikerViewFramingNdc = 0.78f;

	/** The scorer is kept framed from the start of the shot until this long after contact (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikerViewScorerFrameSec = 0.25f;

	/** The posts are kept framed over this long at the end of the shot (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float StrikerViewPostsFrameSec = 0.6f;

	/** Lowest lens tilt (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "-60.0", ClampMax = "0.0"))
	float StrikerViewMinPitchDeg = -35.f;

	/** Highest lens tilt through the apex (degrees; the other replay angles stop at +25). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay|StrikerView", meta = (ClampMin = "10.0", ClampMax = "60.0"))
	float StrikerViewMaxPitchDeg = 40.f;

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
