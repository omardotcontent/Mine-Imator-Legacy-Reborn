#pragma once

#include "Common.hpp"
#include "Type/StringType.hpp"
#include "Type/VarType.hpp"
#include "Asset/Sound.hpp"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QString>
#include <QStringList>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace CppProject
{
	struct ScopeAny;

	class AsyncLoader
	{
	public:
		struct UIItemInfo
		{
			uint64_t id = 0;
			QString name;
			QString status;
			double progress = 0.0;
			bool active = false;
		};

		static AsyncLoader& Instance();

		void Start();
		void Shutdown();

		bool IsBusy() const;
		bool ShouldDrawUI() const;
		bool IsPreservingProjectReset() const { return preservingProjectReset_; }
		bool IsSyncResLoadActive() const { return syncResLoadDepth_ > 0; }
		bool IsResourcePending(IntType resId) const;
		bool IsMouseOverUI() const { return mouseOverUI_; }

		// Lifecycle & cancellation
		void CancelAll(ScopeAny self, bool showToast = true);
		void OnProjectReset();

		// Entrypoints
		bool QueueProjectLoad(ScopeAny self, const StringType& fn);
		bool QueueAssetLoad(ScopeAny self, const StringType& fn);
		bool QueueResourceLoad(IntType resId, BoolType reload, const StringType& loadFolder, const StringType& saveFolder);

		// Called by res_load_scenery / res_load_pack when their current stage finishes via load_next()
		bool OnLegacyStageFinished(ScopeAny self);

		// Pre-decoded QImage cache (worker -> main thread)
		void PutPredecodedImage(const QString& path, const QImage& img);
		bool TakePredecodedImage(const QString& path, QImage& outImg);
		void ClearPredecodedImages();

		// Called once per frame from app_event_step (main thread)
		void Step(ScopeAny self);

		// Non-blocking UI drawing (main thread)
		void DrawShortcutBarSection(ScopeAny self, RealType barX, RealType barY, RealType barW, RealType barH);
		void DrawOverlay(ScopeAny self);

		// Guard Save / Export while assets are still loading
		bool WarnIfBusyForAction(ScopeAny self, const char* langKey);

		// Active pre-decompressed bytes for res_load_scenery "open" stage
		static const QByteArray* GetActiveSceneryBytes();

	private:
		AsyncLoader() = default;
		~AsyncLoader();

		AsyncLoader(const AsyncLoader&) = delete;
		AsyncLoader& operator=(const AsyncLoader&) = delete;

		enum class TaskKind
		{
			ProjectPrep,
			AssetPrep,
			ImageResource,
			AudioResource,
			ModelResource,
			SceneryResource,
			PackResource,
			FontResource
		};

		struct WorkerTask
		{
			uint64_t id = 0;
			uint64_t generation = 0;
			int priority = 0; // higher runs first
			TaskKind kind = TaskKind::ImageResource;
			IntType resId = -4;
			IntType resType = 0;
			BoolType reload = false;
			BoolType externalMesh = false;
			QString srcPath;
			QString loadFolder;
			QString saveFolder;
			QString filename;
			QString displayName;
			QString activeStatus;
			std::shared_ptr<std::atomic<bool>> cancelFlag;
		};

		struct WorkerResult
		{
			uint64_t id = 0;
			uint64_t generation = 0;
			TaskKind kind = TaskKind::ImageResource;
			IntType resId = -4;
			IntType resType = 0;
			BoolType reload = false;
			BoolType externalMesh = false;
			bool ok = false;
			bool cancelled = false;

			QString srcPath;
			QString effectivePath;
			QString resolvedFilename;
			QString loadFolder;
			QString saveFolder;
			QString displayName;
			QString errorKey;
			QString tempExtractDir;
			bool isLegacy = false;
			bool isZipPack = false;
			bool isSpecialImage = false;
			bool usedMeshCache = false;

			QJsonDocument jsonDoc;
			QByteArray rawBytes;
			QImage image;
			QImage thumbnailImage;
			Sound::DecodedAudio audio;
			QVector<QPair<QString, QImage>> predecodedImages;
		};

		struct ActiveStagedJob
		{
			uint64_t id = 0;
			uint64_t generation = 0;
			IntType resId = -4;
			QString displayName;
			QString loadFolder;
			QString saveFolder;
			QString tempExtractDir;
			QByteArray sceneryBytes;
			bool isMeshCache = false;
			int meshCacheDepth = 0;
			int meshCacheVb = 0;
			bool meshCacheHeaderRead = false;
			qint64 meshCacheStreamPos = 0;
			double progress = 0.0;
			QString statusText;
		};

		void WorkerLoop();
		WorkerResult ExecuteWorkerTask(const WorkerTask& task);
		static QString NormalizePathKey(const QString& path);
		static bool CopyFileToFolderIfNeeded(const QString& srcPath, const QString& saveFolder, const QString& filename);
		static void PredecodeModelCompanionImages(const QString& modelPath, QVector<QPair<QString, QImage>>& outImages, std::atomic<bool>* cancelFlag);
		static void PredecodePackImages(const QString& packDir, QVector<QPair<QString, QImage>>& outImages, std::atomic<bool>* cancelFlag);

		void PushWorkerTask(WorkerTask&& task);
		void FinalizeWorkerResult(ScopeAny self, WorkerResult&& res);
		void FinalizeProjectPrep(ScopeAny self, WorkerResult&& res);
		void FinalizeAssetPrep(ScopeAny self, WorkerResult&& res);
		void FinalizeImageResource(ScopeAny self, WorkerResult&& res);
		void FinalizeAudioResource(ScopeAny self, WorkerResult&& res);
		void FinalizeModelResource(ScopeAny self, WorkerResult&& res);
		void FinalizeFontResource(ScopeAny self, WorkerResult&& res);
		void StartStagedScenery(ScopeAny self, WorkerResult&& res);
		void StartStagedPack(ScopeAny self, WorkerResult&& res);
		void StepActiveScenery(ScopeAny self);
		void StepActivePack(ScopeAny self);
		void RefreshAfterResourceLoaded(ScopeAny self, IntType resId, IntType resType);
		void MarkItemCompleted(uint64_t id);
		void UpdateTaskbarProgress();
		void ResetCountersIfIdle();
		void CleanupTempDir(const QString& dir);

		void DrawProgressPill(ScopeAny self, RealType x, RealType y, RealType w, RealType h, bool docked);
		void DrawExpandedDrawer(ScopeAny self, RealType anchorRightX, RealType anchorBottomY);

		mutable std::mutex mutex_;
		std::condition_variable cv_;
		std::vector<std::thread> workers_;
		bool started_ = false;
		bool stopping_ = false;

		std::atomic<uint64_t> generation_{ 1 };
		uint64_t nextTaskId_ = 1;

		std::deque<WorkerTask> pendingWorkerTasks_;
		std::deque<WorkerResult> completedWorkerResults_;
		std::deque<WorkerResult> queuedSceneryResults_;
		std::deque<WorkerResult> queuedPackResults_;

		std::unique_ptr<ActiveStagedJob> activeScenery_;
		std::unique_ptr<ActiveStagedJob> activePack_;

		// Tracking active & queued items for UI + fast pending lookup
		QVector<UIItemInfo> trackedItems_;
		QHash<IntType, int> pendingResCounts_;
		QVector<std::shared_ptr<std::atomic<bool>>> activeCancelFlags_;
		QStringList deferredTempDirs_;
		QString unzipBaseDir_;

		// Pre-decoded image cache (keyed by NormalizePathKey)
		mutable std::mutex imgCacheMutex_;
		QHash<QString, QImage> predecodedImageCache_;
		size_t predecodedImageBytes_ = 0;

		// Counters & UI state (main thread)
		int totalCount_ = 0;
		int completedCount_ = 0;
		double smoothedProgress_ = 0.0;
		double doneFadeTimer_ = 0.0;
		bool hadActiveWork_ = false;
		bool drawerOpen_ = false;
		bool mouseOverUI_ = false;
		bool cancelBtnPressed_ = false;
		bool drawerCancelBtnPressed_ = false;
		bool pillPressed_ = false;
		bool taskbarActive_ = false;
		bool preservingProjectReset_ = false;
		int syncResLoadDepth_ = 0;
		RealType lastAnchorRightX_ = 0.0;
		RealType lastAnchorBottomY_ = 0.0;
		bool drewInShortcutBarThisFrame_ = false;
		RealType spinnerAngle_ = 0.0;

		static const QByteArray* s_activeSceneryBytes_;
	};
}
