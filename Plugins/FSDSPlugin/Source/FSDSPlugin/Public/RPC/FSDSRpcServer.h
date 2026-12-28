#pragma once

#include "CoreMinimal.h"
#include "RPC/FSDSUdpBroadcaster.h"  // FFSDSSensorFrame
#include "Sensors/FSDSImuSensor.h"   // UFSDSImuSensor::FImuOutput
#include <memory>
#include <thread>
#include <atomic>
#include <vector>
#include <mutex>

class FSocket;
class AFSDSVehiclePawn;
class AFSDSReferee;
class UWorld;

/**
 * FSDS RPC Server — TCP server on port 41451.
 * Protocol: "method_name [args]\n" -> "json_response\n"
 *
 * Simulation control: simPause, simResume, simStep, simSetVehiclePose
 *   (the legacy `reset` method was removed in fix/12 — it tried to
 *    OpenLevel and crashed the editor. `simSetVehiclePose` plus the
 *    plugin's ReleaseEbs is the supported soft-reset path.)
 * Object APIs: listSceneObjects, getObjectPose, setObjectPose
 */
class FSDSPLUGIN_API FFSDSRpcServer
{
public:
	FFSDSRpcServer();
	~FFSDSRpcServer();

	void Start(uint16 Port = 41451);
	void Stop();

	// AF_UNIX (UDS) listener (StartUds/StopUds) was removed in
	// the #322 follow-up. It only ever served the LiDAR-over-UDS
	// experiment that #322 retired; the no-op StreamSensorsUds stub
	// kept alongside it provided no value. UDS senders for sensors
	// can be revived later as a small, scoped feature when bandwidth
	// pressure on the TCP sensor stream actually shows up — none of
	// the previous infrastructure is needed for that and dragging it
	// along just costs cognitive overhead.

	void SetVehiclePawn(AFSDSVehiclePawn* Pawn) { VehiclePawn = Pawn; }
	void SetReferee(AFSDSReferee* Ref) { Referee = Ref; }
	void SetSettingsString(const FString& Settings) { SettingsString = Settings; }
	void SetWorld(UWorld* InWorld) { World = InWorld; }
	void SetUdpBroadcaster(class FFSDSUdpBroadcaster* Broadcaster) { UdpBroadcaster = Broadcaster; }

	bool IsRunning() const { return bRunning; }

	// --- For the in-sim menu: the RPC's own code, called on the game thread. ---

	/** Resolve a track name or path the way loadTrack does. */
	static FString ResolveTrackPath(const FString& NameOrPath);
	/** Where loadTrack looks for a bare track name, in search order. */
	static TArray<FString> TrackSearchDirs();
	/** loadTrack: spawn the cones, reset the referee, put the car on the start gate. */
	FString LoadTrackLocal(const FString& NameOrPath);
	/** resetScenario without a seed: the car back on the start gate, counters cleared. */
	FString ResetScenarioLocal();
	/** enableApiControl / disableApiControl. */
	void SetApiControl(bool bEnabled);
	/** Bumped each time a client loads a track or resets the scenario over RPC. */
	uint32 GetExternalSessionGeneration() const { return ExternalSessionGen.load(); }

private:
	void BindMethods();
	void ServerThreadFunc();
	void HandleClient(FSocket* ClientSocket);
	FString ProcessRequest(const FString& Request);
	FString LoadTrackOnGameThread(const FString& TrackPath);
	FString ResetScenarioOnGameThread(bool bHasSeed, int32 NewSeed, bool bAtTickStart);
	bool ProcessBinaryRequest(const FString& Request, FSocket* ClientSocket);

	/** Streaming modes — hold connection open and push data continuously.
	 *  StreamLidar was retired in #322 (TCP LiDAR moved to chunked UDP
	 *  via FSDSUdpBroadcaster::BroadcastLidarFrame to dodge a macOS
	 *  Docker Desktop TCP loopback throughput cap that no longer
	 *  exists on modern Docker Desktop). PR-#482 brings TCP LiDAR
	 *  back as the primary transport because the UDP path's wedge
	 *  modes (userspace UDP proxy losing bindings under sustained
	 *  fragmented load on Mac/Windows Docker Desktop, kernel rcvbuf
	 *  overflow in WSL2 on Windows) are structurally unfixable
	 *  cross-platform from inside the plugin. */
	void StreamSensors(FSocket* ClientSocket);
	/** bOrganised: "streamLidar2" — 48-byte V2 header and, on the GPU path,
	 *  every ray in the car's Hesai order (FFSDSLidarStreamHeaderV2). */
	void StreamLidar(FSocket* ClientSocket, bool bOrganised = false);
	/** The other way: the stack's viz_relay sends the pipeline view (FFSDSPipelineView). */
	void StreamViz(FSocket* ClientSocket);
	uint32 StreamFrameCounter = 0;

	/** Pack the sensor stream's frame from the current tick's state. Game
	 *  thread only: it reads the pawn, its sensor components and the referee. */
	void PackSensorFrame(FFSDSSensorFrame& Frame) const;
	/** OnWorldPostActorTick: snapshot this tick's frame for StreamSensors. */
	void CaptureSensorFrame(UWorld* InWorld);

	// The latest tick's sensor frame (#643). Packed on the game thread once
	// per world tick, after every actor has ticked; each StreamSensors loop
	// copies it, so a frame never mixes state from two ticks.
	FCriticalSection LatestSensorFrameLock;
	FFSDSSensorFrame LatestSensorFrame;
	bool bHasLatestSensorFrame = false;
	// IMU samples not yet sent, oldest first, under LatestSensorFrameLock.
	// The IMU emits ~6.7 per tick at 400 Hz; StreamSensors sends one frame
	// per sample (the latest tick's frame with that sample's IMU fields).
	TArray<UFSDSImuSensor::FImuOutput> PendingImuSamples;
	FDelegateHandle PostActorTickHandle;

	/** Run Fn on the game thread at the start of the next world tick, before
	 *  any actor ticks, and block up to TimeoutSec for its result. */
	FString CallAtNextTickStart(TFunction<FString()> Fn, double TimeoutSec,
		const FString& OnTimeout, const TCHAR* Tag);
	/** OnWorldPreActorTick: run the work CallAtNextTickStart queued. */
	void RunTickStartWork(UWorld* InWorld);
	FCriticalSection TickStartWorkLock;
	TArray<TFunction<void()>> TickStartWork;
	FDelegateHandle PreActorTickHandle;
	uint32 LidarStreamFrameCounter = 0;

	// Engine frame delta (s), sampled on the game thread at the end of every
	// frame. UE 5.8 lets only the game thread read FApp time, so the RPC
	// threads (getSimStatus fps) read this copy instead.
	std::atomic<float> LastFrameDeltaSec{0.f};
	FDelegateHandle EndFrameHandle;

	// Cached binary data for thread-safe transfer
	TArray<uint8> CachedImageData;
	TArray<float> CachedLidarData;
	FCriticalSection BinaryDataLock;

	std::unique_ptr<std::thread> ServerThread;
	// Active per-connection worker threads. HandleClient runs in one of
	// these; Stop() joins all of them so they cannot outlive the server
	// object and dereference freed `this` in `HandleClient`'s bRunning
	// check or in any AsyncTask lambda they dispatched.
	std::vector<std::thread> ClientThreads;
	std::mutex ClientThreadsMutex;
	std::atomic<bool> bRunning{false};
	std::atomic<bool> bApiControlEnabled{false};
	std::atomic<uint32> ExternalSessionGen{0};
	std::atomic<bool> bSimPaused{false};
	uint16 ServerPort = 41451;

	AFSDSVehiclePawn* VehiclePawn = nullptr;
	AFSDSReferee* Referee = nullptr;
	UWorld* World = nullptr;
	FString SettingsString;
	/** The packaged build's build.json on one line, read at Start(); empty without one. */
	FString BuildInfoString;
	class FFSDSUdpBroadcaster* UdpBroadcaster = nullptr;

	// Start-gate pose set by loadTrack when car_aligned=true. Returned by
	// getStartGatePose so the ROS bridge always resets to the right gate
	// (position AND track-aligned heading) even after the car has driven
	// away from it. Without the rotation, /reset put the car at the right
	// xy but facing whatever direction it had ended up in.
	FVector LastStartGateLoc_UE = FVector::ZeroVector;
	FQuat   LastStartGateRot_UE = FQuat::Identity;
	bool bHasStartGate = false;

	// Cached car controls for immediate readback (set from TCP thread
	// before game thread applies). Field names mirror the canonical
	// FCarControls in FSDSVehiclePawn.h: `Regen` is the rear-axle motor
	// regen demand (the only retarding channel folded into the EMRAX
	// motor command — there is no hydraulic friction brake on the IFS-08).
	struct FCachedControls {
		float Throttle = 0.f;
		float Steering = 0.f;
		float Regen = 0.f;
		bool bHandbrake = false;
		bool bIsManualGear = false;
		int32 ManualGear = 0;
		bool bGearImmediate = true;
	};
	FCachedControls CachedControls;
};
