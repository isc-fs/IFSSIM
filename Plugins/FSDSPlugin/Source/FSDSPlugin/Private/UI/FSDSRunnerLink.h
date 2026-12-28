#pragma once

#include "CoreMinimal.h"

/**
 * The shared queue: this PC is also a benchweb runner, and the sim and its
 * agent (ifs-runner) share it. No sign-in: two files in the agent's data
 * folder (IFS_RUNNER_DATA, else ~/.local/share/ifs-runner).
 *
 *   queue.json  the agent's: the runner, the session lock's path, the team's
 *               jobs for this PC
 *   sim.json    ours: whether someone is driving, and "Pause team jobs"
 *
 * The session lock (the one the agent, the local worker and the CI scripts
 * flock) decides who has the sim: driving holds it, so a team job waits, and
 * while a team job holds it nothing drives from here.
 *
 * On a PC with no runner nothing is written; the lock is still taken.
 * Game thread only.
 */
class FFSDSRunnerLink
{
public:
	struct FRun { FString Scenario, Seed, Outcome, BestLap, Cones; bool bFinished = false; };
	struct FJob
	{
		int32 Id = 0;
		FString Label, Type, State, Who, Created, Error, Log, Dir;
		FString Phase;   // the job the agent has: held | preparing | running (it has the sim's lock)
		TArray<bool> Squares;
		TArray<FRun> Runs;
	};

	static FFSDSRunnerLink& Get();

	/** Each frame: reads and writes the files about once a second (bNow: at once). */
	void Tick(bool bNow = false);

	/** A runner agent has run on this PC. */
	bool IsSetUp() const { return bSetUp; }
	/** ...and runs now. */
	bool IsAlive() const { return bAlive; }
	const FString& Runner() const { return Name; }
	const FString& Url() const { return BenchwebUrl; }
	/** The team's jobs for this PC, newest first. */
	const TArray<FJob>& Jobs() const { return List; }
	/** Changes when Jobs or the agent's state does. */
	const FString& Revision() const { return Shown; }
	/** The team job that has this PC now, or null. */
	const FJob* Using() const;
	/** A team job waits because someone drives here. */
	bool IsJobWaiting() const;
	/** "autocross, from ulla". */
	static FString Describe(const FJob& Job);

	/** "Pause team jobs": lasts while the sim runs. */
	bool IsPaused() const { return bPaused; }
	void SetPaused(bool bInPaused);

	/** Take the sim for driving. False: something else has it, Why says what. */
	bool Hold(FString& Why);
	void Release();
	bool IsHolding() const;
	/** The sim is closing: the agent mustn't think it is still in use. */
	void Shutdown();

	static FString DataDir();

private:
	void Read();
	void Write() const;
	static FString SimFile();
	FString LockPath() const;

	bool bSetUp = false, bAlive = false, bPaused = false;
	FString Name, BenchwebUrl, Lock, Shown;
	TArray<FJob> List;
	double NextAt = 0.0;
#if PLATFORM_WINDOWS
	void* Handle = nullptr;
#else
	int Fd = -1;
#endif
};
