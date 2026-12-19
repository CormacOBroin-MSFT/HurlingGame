#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HurlCameraUserSettings.h"
#include "HurlPlaytestSim.h"
#include "HurlingPracticeController.h"
#include "HurlingPracticeMode.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

// Blind regression tests for PR A review fixes (R1):
//   HurlingGame.RF.NeonBlind.PrAFix.SimCameraIsolation — a hurl.Sim.Run session must ignore a polluted
//   GameUserSettings camera choice and start on the default views (Broadcast in team play, BeAPro in Be a Pro,
//   standard closeness presets), and record Broadcast on frame 1 of the sim's _camera.csv.

namespace HurlNeonBlindPrAFix
{
	UWorld* FindGameWorld()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (UWorld* World = Context.World(); World && World->IsGameWorld() && World->HasBegunPlay())
			{
				return World;
			}
		}
		return nullptr;
	}

	TSet<FString> SnapshotSimCsvs(const FString& SimDir)
	{
		TArray<FString> Found;
		IFileManager::Get().FindFiles(Found, *(SimDir / TEXT("*.csv")), true, false);
		return TSet<FString>(Found);
	}

	class FSimCameraIsolationCommand : public IAutomationLatentCommand
	{
	public:
		explicit FSimCameraIsolationCommand(FAutomationTestBase& InTest)
			: Test(InTest)
			, Deadline(FPlatformTime::Seconds() + 30.0)
		{
		}

		~FSimCameraIsolationCommand() override
		{
			UHurlCameraUserSettings::SetStorageOverride(FString());
			if (!TempIni.IsEmpty())
			{
				IFileManager::Get().Delete(*TempIni, false, true, true);
			}
			for (const FString& Created : CreatedSimFiles)
			{
				IFileManager::Get().Delete(*(SimDir / Created), false, true, true);
			}
		}

		bool Update() override
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("SimCameraIsolation timed out waiting for hurl.Sim.Run to complete."));
				return true;
			}

			UWorld* World = FindGameWorld();
			if (!World)
			{
				Test.AddError(TEXT("Run this blind test in the game's standalone client."));
				return true;
			}
			auto* Mode = World->GetAuthGameMode<AHurlingPracticeMode>();
			auto* Controller = World->GetFirstPlayerController<AHurlingPracticeController>();
			if (!Mode || !Controller)
			{
				Test.AddError(TEXT("Match mode or controller missing."));
				return true;
			}

			if (!FApp::UseFixedTimeStep() || FApp::GetFixedDeltaTime() <= 0.0)
			{
				// hurl.Sim.Run requires a fixed timestep (-UseFixedTimeStep -FPS=60); skip cleanly in Variable tier.
				return true;
			}

			if (Phase == 0)
			{
				Mode->SetDrill(*Controller, EPracticeDrill::Match);
				SimDir = FPaths::ProjectSavedDir() / TEXT("Sim");
				IFileManager::Get().MakeDirectory(*SimDir, true);
				ExistingSimFiles = SnapshotSimCsvs(SimDir);

				TempIni = FPaths::ProjectSavedDir() / TEXT("Automation")
					/ FString::Printf(TEXT("PrAFixPolluted_%s.ini"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
				const FString Polluted = FString::Printf(
					TEXT("[%s]\nTeamPlayCamera=%d\nBeAProCamera=%d\nBroadcastCloseness=0\nEndToEndCloseness=4\nProAngledCloseness=0\nProCloseness=4\n"),
					*UHurlCameraUserSettings::GetConfigSection(),
					static_cast<int32>(EHurlingCameraView::ProAngled),
					static_cast<int32>(EHurlingCameraView::EndToEnd));
				if (!Test.TestTrue(TEXT("Write polluted GameUserSettings INI"), FFileHelper::SaveStringToFile(Polluted, *TempIni)))
				{
					return true;
				}

				UHurlCameraUserSettings::SetStorageOverride(TempIni);
				Controller->SetCameraView(EHurlingCameraView::ProAngled);
				Test.TestEqual(TEXT("Precondition: settings loaded polluted ProAngled"),
					static_cast<int32>(UHurlCameraUserSettings::Get().GetCamera(false)),
					static_cast<int32>(EHurlingCameraView::ProAngled));
				Test.TestEqual(TEXT("Precondition: controller starts on polluted ProAngled"),
					static_cast<int32>(Controller->GetCameraView()),
					static_cast<int32>(EHurlingCameraView::ProAngled));

				GEngine->Exec(World, TEXT("hurl.Sim.Run 1 0.005 120600"));
				Phase = 1;
				return false;
			}

			if (Phase == 1)
			{
				if (UHurlPlaytestSim::ActiveStats(World) != nullptr)
				{
					if (!bCheckedActiveSim)
					{
						bCheckedActiveSim = true;
						const UHurlCameraUserSettings& Settings = UHurlCameraUserSettings::Get();
						Test.TestEqual(TEXT("Sim resets team-play camera setting to default Broadcast"),
							static_cast<int32>(Settings.GetCamera(false)),
							static_cast<int32>(UHurlCameraUserSettings::GetDefaultCamera(false)));
						Test.TestEqual(TEXT("Sim resets Be a Pro camera setting to default BeAPro"),
							static_cast<int32>(Settings.GetCamera(true)),
							static_cast<int32>(UHurlCameraUserSettings::GetDefaultCamera(true)));
						Test.TestEqual(TEXT("Sim resets Broadcast closeness to default"),
							Settings.GetPreset(EHurlingCameraView::Broadcast),
							UHurlCameraUserSettings::DefaultBroadcastCloseness);
						Test.TestEqual(TEXT("Sim controller view is default Broadcast (not polluted ProAngled)"),
							static_cast<int32>(Controller->GetCameraView()),
							static_cast<int32>(UHurlCameraUserSettings::GetDefaultCamera(false)));
					}
					Phase = 2;
				}
				return false;
			}

			if (Phase == 2)
			{
				if (UHurlPlaytestSim::ActiveStats(World) != nullptr)
				{
					return false;
				}

				const TSet<FString> After = SnapshotSimCsvs(SimDir);
				FString CameraCsv;
				for (const FString& File : After)
				{
					if (!ExistingSimFiles.Contains(File))
					{
						CreatedSimFiles.Add(File);
						if (File.EndsWith(TEXT("_camera.csv")))
						{
							CameraCsv = SimDir / File;
						}
					}
				}

				if (Test.TestFalse(TEXT("Sim produced a _camera.csv file"), CameraCsv.IsEmpty()))
				{
					TArray<FString> Lines;
					if (Test.TestTrue(TEXT("Read _camera.csv"), FFileHelper::LoadFileToStringArray(Lines, *CameraCsv))
						&& Test.TestTrue(TEXT("_camera.csv has header and at least one frame"), Lines.Num() >= 2))
					{
						TArray<FString> HeaderCols;
						TArray<FString> Frame1Cols;
						Lines[0].ParseIntoArray(HeaderCols, TEXT(","), false);
						Lines[1].ParseIntoArray(Frame1Cols, TEXT(","), false);
						const int32 ViewIdx = HeaderCols.IndexOfByKey(TEXT("view"));
						if (Test.TestTrue(TEXT("_camera.csv header contains 'view' column"), ViewIdx != INDEX_NONE && ViewIdx < Frame1Cols.Num()))
						{
							Test.TestEqual(TEXT("Frame 1 camera view in _camera.csv is Broadcast"), Frame1Cols[ViewIdx], FString(TEXT("Broadcast")));
						}
					}
				}
				return true;
			}

			return true;
		}

	private:
		FAutomationTestBase& Test;
		const double Deadline;
		int32 Phase = 0;
		bool bCheckedActiveSim = false;
		FString TempIni;
		FString SimDir;
		TSet<FString> ExistingSimFiles;
		TArray<FString> CreatedSimFiles;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FHurlNeonBlindPrAFixSimCameraIsolationTest,
	"HurlingGame.RF.NeonBlind.PrAFix.SimCameraIsolation",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlNeonBlindPrAFixSimCameraIsolationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	ADD_LATENT_AUTOMATION_COMMAND(HurlNeonBlindPrAFix::FSimCameraIsolationCommand(*this));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
