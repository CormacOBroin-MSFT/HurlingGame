#pragma once

#include "CoreMinimal.h"

class AHurlingPlayer;

/** The activity the practice mode is running: the setup menu, one of the three drills, or the 15-a-side match. */
enum class EPracticeDrill : uint8 { Setup, FirstTouch, Contact, Solo, Match };

/** The match flow as the game state publishes it (HurlMatchRules::DerivePhase). A ready set piece is Live. */
enum class EHurlMatchPhase : uint8 { Setup, Drill, Live, Stoppage, HalfTime, FullTime };

/** Be a Pro: the human pro's call for the sliotar. */
struct FHurlProCall
{
	TWeakObjectPtr<AHurlingPlayer> Caller;
	/** The teammate on the ball who heard it (he looked round at the caller). */
	TWeakObjectPtr<AHurlingPlayer> Listener;
	double PressedAt = -100.0;
	double HeardAt = -1.0;
	double AnsweredAt = -1.0;
	/** Live while unheard for UHurlBeAProTuning::CallWindowSec, then once heard until the carrier's next real pass
	 *  decision (CallHeardMaxSec at most): the carrier weighs the caller as if he had just scanned him. */
	bool bActive = false;
	/** The listener still has the sliotar and has not played it elsewhere. */
	bool bAwaitingAnswer = false;
	/** The listener's pass decision picked the caller (his wind-up is under way). */
	bool bPassChosen = false;
	bool bAnswered = false;
};

/** Be a Pro: where the pro's role wants him off the ball, and whether the HUD shows it. */
struct FHurlProIndicator
{
	/** Where the pro's role wants him off the ball (the AI teammates' shape slot for his shirt). */
	FVector Target = FVector::ZeroVector;
	double DistanceCm = 0.0;
	bool bValid = false;
	/** Shown while he is off the ball, out of position (with hysteresis) and not in the play. */
	bool bVisible = false;
};
