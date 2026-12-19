#pragma once

#include "CoreMinimal.h"
#include "HurlModeService.h"
#include "HurlProDirector.generated.h"

class AHurlingPracticeController;

/** Be a Pro: the ledger, the call for a pass, involvement and the position indicator. */
UCLASS(Within=HurlingPracticeMode)
class UHurlProDirector final : public UHurlModeService
{
	GENERATED_BODY()

public:
	AHurlingPlayer* GetProHurler() const;
	bool CallForPass(AHurlingPlayer& Caller);
	bool IsHearingProCall(const AHurlingPlayer& Passer, const AHurlingPlayer& Candidate) const;
	void NoteProCallDecision(const AHurlingPlayer& Carrier, const AHurlingPlayer* PassedTo);
	float GetProRating() const;
	void RecordProTackle(const AHurlingPlayer& Initiator, const AHurlingPlayer& Opponent, EHurlTackleOutcome Outcome);
	/** ResetMatch's Be a Pro reset: the ledger and the director's own state. */
	void ResetState();
	/** Every match tick: keeps the human on the pro and runs the call window. */
	void TickControl(AHurlingPracticeController& Controller);
	/** Live play: the involvement ledger, the positioning time and the indicator. */
	void TickPlay(float DeltaSeconds);
	/** The human's ledger (his player state), or ScratchPro when there is no human player state. Read-only. */
	const FHurlProState& Ledger() const;
	/** The pro's role target from the match shape (read by the indicator). */
	void SetRoleTarget(const FVector& Target) { ProRoleTarget = Target; bProRoleTargetValid = true; }
	/** Play stopped with a pass of the pro's still in the air: it did not find a teammate. */
	void NoteStoppageWithPassInFlight();
	void ClearPassPending() { bProPassPending = false; }

private:
	/** The ledger's write path: the base class's ProLedger() forwarder and, until RF2b-5a, the mode's match code. */
	friend class UHurlModeService;
	friend class AHurlingPracticeMode;
	FHurlProState& MutableLedger() const;

	FVector ProRoleTarget = FVector::ZeroVector;
	bool bProRoleTargetValid = false;
	/** The ledger's view of the last tick: the carrier, and a pass of the pro's still looking for a teammate. */
	TWeakObjectPtr<const AHurlingPlayer> ProObservedCarrier;
	bool bProPassPending = false;
	/** The Be a Pro ledger when there is no human player state (keeps every write path alive). */
	mutable FHurlProState ScratchPro;
};
