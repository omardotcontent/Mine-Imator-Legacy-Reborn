#include "Asset/AsyncLoader.hpp"

#include "AppHandler.hpp"
#include "Asset/Buffer.hpp"
#include "Asset/MeshFiles.hpp"
#include "Asset/Sound.hpp"
#include "Asset/Sprite.hpp"
#include "Asset/VertexBuffer.hpp"
#include "Generated/Scripts.hpp"
#include "World/GZIP.hpp"

#include <QDataStream>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonParseError>
#include <algorithm>
#include <cmath>

#define ZIP_STATIC
#include <zip.h>

namespace CppProject
{
	extern IntType json_load_from_doc(const QJsonDocument& loadDoc, IntType typeMapId = 0);
	extern void anim_layers_finish_load(ScopeAny self);
	extern void render_invalidate_shadow_cache();
	extern BoolType res_load_mesh_obj_gltf(ScopeAny self, StringType fn);

	const QByteArray* AsyncLoader::s_activeSceneryBytes_ = nullptr;

	namespace
	{
		constexpr uchar kBlockMeshCacheFormat = 2;
		constexpr double kMainThreadBudgetMs = 6.0;
		constexpr size_t kMaxPredecodedCacheBytes = 256ull * 1024ull * 1024ull;

		bool IsVideoExtension(const QString& extLower)
		{
			return extLower == "mp4" || extLower == "webm" || extLower == "mov" ||
				extLower == "avi" || extLower == "mkv" || extLower == "m4v" || extLower == "gif";
		}

		bool IsDecodableImageExtension(const QString& extLower)
		{
			return extLower == "png" || extLower == "jpg" || extLower == "jpeg" ||
				extLower == "bmp" || extLower == "tga" || extLower == "webp";
		}

		QByteArray StripUtf8Bom(const QByteArray& bytes)
		{
			if (bytes.size() >= 3 &&
				(uchar)bytes[0] == 0xEF &&
				(uchar)bytes[1] == 0xBB &&
				(uchar)bytes[2] == 0xBF)
				return bytes.mid(3);
			return bytes;
		}

		// Thread-safe zip extraction using pure QString/libzip (never touches Mine-imator's non-thread-safe StringType table)
		int UnzipArchiveQt(const QString& src, const QString& dst, std::atomic<bool>* cancelFlag = nullptr)
		{
			int err = 0;
			const QByteArray srcUtf8 = QFile::encodeName(src);
			struct zip* za = zip_open(srcUtf8.constData(), 0, &err);
			if (!za)
				return -1;

			const zip_int64_t numEntries = zip_get_num_entries(za, 0);
			int files = 0;
			int numFiles = (int)numEntries;
			for (zip_int64_t i = 0; i < numEntries; i++)
			{
				if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
				{
					zip_close(za);
					return -2;
				}
				struct zip_stat sb;
				if (zip_stat_index(za, (zip_uint64_t)i, 0, &sb) != 0)
					continue;

				const QString rawName = QString::fromUtf8(sb.name);
				if (rawName.endsWith('/'))
				{
					numFiles--;
					continue;
				}
				const QString relName = QDir::cleanPath(rawName);
				if (relName.isEmpty() || relName == "." || relName.startsWith("..") || QDir::isAbsolutePath(relName))
				{
					numFiles--;
					continue;
				}
				const QString fileName = QDir(dst).filePath(relName);
				const QFileInfo info(fileName);
				if (!QDir(info.path()).exists())
					QDir().mkpath(info.path());

				struct zip_file* zf = zip_fopen_index(za, (zip_uint64_t)i, 0);
				if (!zf)
					continue;
				QFile file(fileName);
				AddPerms(file);
				if (!file.open(QFile::WriteOnly))
				{
					zip_fclose(zf);
					continue;
				}

				int64_t sum = 0;
				bool readErr = false;
				char buf[8192];
				while (sum < (int64_t)sb.size)
				{
					const zip_int64_t readNum = zip_fread(zf, buf, sizeof(buf));
					if (readNum <= 0)
					{
						readErr = true;
						break;
					}
					if (file.write(buf, readNum) < 0)
					{
						readErr = true;
						break;
					}
					sum += readNum;
				}
				file.close();
				zip_fclose(zf);
				if (!readErr)
					files++;
			}

			if (zip_close(za) < 0)
				return -1;
			return (files > 0 || numFiles == 0) ? 1 : -1;
		}

		QString FindFileInDirByExtensions(const QString& dirPath, const QStringList& exts)
		{
			QDir dir(dirPath);
			if (!dir.exists())
				return {};
			const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
			// Match in extension priority order so .miproject / .miobject / .miparticles beat bundled .mimodel/.schematic files
			for (const QString& wantedExt : exts)
			{
				for (const QFileInfo& fi : entries)
				{
					const QString suffix = "." + fi.suffix().toLower();
					if (suffix == wantedExt)
						return fi.absoluteFilePath();
				}
			}
			return {};
		}

		QString FindFirstAssetInUnzipDir(const QString& rootDir)
		{
			static const QStringList kAssetExts = {
				".miproject", ".miobject", ".miparticles", ".miframes",
				".mproj", ".mani", ".object", ".particles", ".keyframes",
				".mimodel", ".obj", ".gltf", ".glb", ".fbx", ".bbmodel",
				".schematic", ".schem", ".litematic", ".nbt", ".blocks"
			};
			QString found = FindFileInDirByExtensions(rootDir, kAssetExts);
			if (!found.isEmpty())
				return found;
			QDir dir(rootDir);
			const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
			for (const QFileInfo& sub : subdirs)
			{
				found = FindFileInDirByExtensions(sub.absoluteFilePath(), kAssetExts);
				if (!found.isEmpty())
					return found;
			}
			// Check one level deeper for zips with nested wrapper folders
			for (const QFileInfo& sub : subdirs)
			{
				QDir subDir(sub.absoluteFilePath());
				const QFileInfoList nested = subDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
				for (const QFileInfo& n : nested)
				{
					found = FindFileInDirByExtensions(n.absoluteFilePath(), kAssetExts);
					if (!found.isEmpty())
						return found;
				}
			}
			return {};
		}

		QString MakeUniqueTempSubdir(const QString& baseDir, const QString& prefix, uint64_t id)
		{
			QString base = baseDir;
			if (base.isEmpty())
				base = QDir::tempPath() + "/mi_async_unzip/";
			if (!base.endsWith('/') && !base.endsWith('\\'))
				base += '/';
			QString path = base + prefix + "_" + QString::number((qulonglong)id) + "/";
			QDir().mkpath(path);
			return path;
		}
	}

	AsyncLoader& AsyncLoader::Instance()
	{
		static AsyncLoader inst;
		return inst;
	}

	AsyncLoader::~AsyncLoader()
	{
		Shutdown();
	}

	void AsyncLoader::Start()
	{
		// Capture unzip_directory on main thread before workers ever touch it (StringType is not thread-safe)
		if (unzipBaseDir_.isEmpty())
			unzipBaseDir_ = StringType(unzip_directory).QStr();

		std::lock_guard<std::mutex> lock(mutex_);
		if (started_)
			return;
		started_ = true;
		stopping_ = false;
		unsigned int hc = std::thread::hardware_concurrency();
		unsigned int numWorkers = std::clamp(hc > 1 ? hc / 2u : 2u, 2u, 4u);
		workers_.reserve(numWorkers);
		for (unsigned int i = 0; i < numWorkers; i++)
			workers_.emplace_back(&AsyncLoader::WorkerLoop, this);
	}

	void AsyncLoader::Shutdown()
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (!started_)
				return;
			stopping_ = true;
			generation_.fetch_add(1, std::memory_order_acq_rel);
			for (auto& flag : activeCancelFlags_)
			{
				if (flag)
					flag->store(true, std::memory_order_relaxed);
			}
			activeCancelFlags_.clear();
			pendingWorkerTasks_.clear();
			completedWorkerResults_.clear();
			queuedSceneryResults_.clear();
			queuedPackResults_.clear();
		}
		cv_.notify_all();
		for (std::thread& t : workers_)
		{
			if (t.joinable())
				t.join();
		}
		workers_.clear();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			started_ = false;
			stopping_ = false;
		}
		activeScenery_.reset();
		activePack_.reset();
		trackedItems_.clear();
		pendingResCounts_.clear();
		for (const QString& dir : deferredTempDirs_)
			CleanupTempDir(dir);
		deferredTempDirs_.clear();
		ClearPredecodedImages();
	}

	bool AsyncLoader::IsBusy() const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return !pendingWorkerTasks_.empty() ||
			!completedWorkerResults_.empty() ||
			!queuedSceneryResults_.empty() ||
			!queuedPackResults_.empty() ||
			!trackedItems_.isEmpty() ||
			activeScenery_ != nullptr ||
			activePack_ != nullptr;
	}

	bool AsyncLoader::ShouldDrawUI() const
	{
		return IsBusy() || doneFadeTimer_ > 0.0;
	}

	bool AsyncLoader::IsResourcePending(IntType resId) const
	{
		std::lock_guard<std::mutex> lock(mutex_);
		return pendingResCounts_.value(resId, 0) > 0;
	}

	const QByteArray* AsyncLoader::GetActiveSceneryBytes()
	{
		return s_activeSceneryBytes_;
	}

	QString AsyncLoader::NormalizePathKey(const QString& path)
	{
		if (path.isEmpty())
			return {};
		QString cleaned = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
	#if OS_WINDOWS
		return cleaned.toLower();
	#else
		return cleaned;
	#endif
	}

	void AsyncLoader::PutPredecodedImage(const QString& path, const QImage& img)
	{
		if (path.isEmpty() || img.isNull())
			return;
		const QString key = NormalizePathKey(path);
		const size_t bytes = (size_t)img.sizeInBytes();
		std::lock_guard<std::mutex> lock(imgCacheMutex_);
		if (predecodedImageBytes_ + bytes > kMaxPredecodedCacheBytes)
			return;
		auto it = predecodedImageCache_.find(key);
		if (it != predecodedImageCache_.end())
			predecodedImageBytes_ -= std::min(predecodedImageBytes_, (size_t)it.value().sizeInBytes());
		predecodedImageCache_.insert(key, img);
		predecodedImageBytes_ += bytes;
	}

	bool AsyncLoader::TakePredecodedImage(const QString& path, QImage& outImg)
	{
		if (path.isEmpty())
			return false;
		const QString key = NormalizePathKey(path);
		std::lock_guard<std::mutex> lock(imgCacheMutex_);
		auto it = predecodedImageCache_.find(key);
		if (it == predecodedImageCache_.end())
			return false;
		outImg = it.value();
		predecodedImageBytes_ -= std::min(predecodedImageBytes_, (size_t)outImg.sizeInBytes());
		predecodedImageCache_.erase(it);
		return !outImg.isNull();
	}

	void AsyncLoader::ClearPredecodedImages()
	{
		std::lock_guard<std::mutex> lock(imgCacheMutex_);
		predecodedImageCache_.clear();
		predecodedImageBytes_ = 0;
	}

	void AsyncLoader::CleanupTempDir(const QString& dir)
	{
		if (dir.isEmpty())
			return;
		QDir d(dir);
		if (d.exists())
			d.removeRecursively();
	}

	void AsyncLoader::OnProjectReset()
	{
		if (preservingProjectReset_)
			return;
		if (global::_app)
			CancelAll(ScopeAny(global::_app->id), false);
	}

	void AsyncLoader::CancelAll(ScopeAny self, bool showToast)
	{
		bool hadWork = IsBusy();
		QStringList tempDirsToClean;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			generation_.fetch_add(1, std::memory_order_acq_rel);
			for (auto& flag : activeCancelFlags_)
			{
				if (flag)
					flag->store(true, std::memory_order_relaxed);
			}
			activeCancelFlags_.clear();
			pendingWorkerTasks_.clear();
			for (const auto& r : completedWorkerResults_)
				if (!r.tempExtractDir.isEmpty()) tempDirsToClean.append(r.tempExtractDir);
			completedWorkerResults_.clear();
			for (const auto& r : queuedSceneryResults_)
				if (!r.tempExtractDir.isEmpty()) tempDirsToClean.append(r.tempExtractDir);
			queuedSceneryResults_.clear();
			for (const auto& r : queuedPackResults_)
				if (!r.tempExtractDir.isEmpty()) tempDirsToClean.append(r.tempExtractDir);
			queuedPackResults_.clear();
			trackedItems_.clear();
			pendingResCounts_.clear();
		}

		if (activeScenery_)
		{
			if (!activeScenery_->tempExtractDir.isEmpty())
				tempDirsToClean.append(activeScenery_->tempExtractDir);
			if (instance_exists(global::mc_builder))
			{
				withOne(obj_builder, global::mc_builder, global::_app ? global::_app->id : noone)
				{
					builder_done(self);
					self->block_tl_list = null_;
					self->build_randomize = false;
				}
			}
			activeScenery_.reset();
		}
		if (activePack_)
		{
			if (!activePack_->tempExtractDir.isEmpty())
				tempDirsToClean.append(activePack_->tempExtractDir);
			activePack_.reset();
		}

		for (const QString& dir : deferredTempDirs_)
			tempDirsToClean.append(dir);
		deferredTempDirs_.clear();
		for (const QString& dir : tempDirsToClean)
			CleanupTempDir(dir);

		// Also clear legacy load_queue
		if (ds_exists(global::load_queue, ds_type_priority))
		{
			while (ds_priority_size(global::load_queue) > IntType(0))
				ds_priority_delete_max(global::load_queue);
		}
		if (global::_app && instance_exists(global::_app->popup_loading))
		{
			ObjType(obj_popup, global::_app->popup_loading)->load_object = null_;
			ObjType(obj_popup, global::_app->popup_loading)->load_script = null_;
			ObjType(obj_popup, global::_app->popup_loading)->progress = 0.0;
		}

		ClearPredecodedImages();
		totalCount_ = 0;
		completedCount_ = 0;
		smoothedProgress_ = 0.0;
		doneFadeTimer_ = 0.0;
		hadActiveWork_ = false;
		drawerOpen_ = false;
		cancelBtnPressed_ = false;
		drawerCancelBtnPressed_ = false;
		pillPressed_ = false;
		UpdateTaskbarProgress();

		if (showToast && hadWork && global::_app)
			toast_new(self, e_toast_INFO, text_get({ StringType("asyncloadcancelled") }));
	}

	bool AsyncLoader::WarnIfBusyForAction(ScopeAny self, const char* langKey)
	{
		if (!IsBusy())
			return false;
		toast_new(self, e_toast_WARNING, text_get({ StringType(langKey) }));
		drawerOpen_ = true;
		return true;
	}

	void AsyncLoader::PushWorkerTask(WorkerTask&& task)
	{
		Start();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			task.id = nextTaskId_++;
			task.generation = generation_.load(std::memory_order_acquire);
			task.cancelFlag = std::make_shared<std::atomic<bool>>(false);
			activeCancelFlags_.append(task.cancelFlag);

			switch (task.kind)
			{
				case TaskKind::ProjectPrep: task.activeStatus = text_get({ StringType("asyncloadproject") }).ToStr().QStr(); break;
				case TaskKind::AssetPrep: task.activeStatus = text_get({ StringType("asyncloadasset") }).ToStr().QStr(); break;
				case TaskKind::ImageResource: task.activeStatus = text_get({ StringType("asyncloadtexture") }).ToStr().QStr(); break;
				case TaskKind::AudioResource: task.activeStatus = text_get({ StringType("asyncloadaudio") }).ToStr().QStr(); break;
				case TaskKind::ModelResource: task.activeStatus = text_get({ StringType("asyncloadmodel") }).ToStr().QStr(); break;
				case TaskKind::SceneryResource: task.activeStatus = text_get({ StringType("asyncloadscenery") }).ToStr().QStr(); break;
				case TaskKind::PackResource: task.activeStatus = text_get({ StringType("asyncloadpack") }).ToStr().QStr(); break;
				case TaskKind::FontResource: task.activeStatus = text_get({ StringType("asyncloadfont") }).ToStr().QStr(); break;
			}

			UIItemInfo info;
			info.id = task.id;
			info.name = task.displayName;
			info.status = text_get({ StringType("asyncloadqueued") }).ToStr().QStr();
			info.progress = 0.0;
			info.active = false;
			trackedItems_.append(info);

			if (task.resId != null_)
				pendingResCounts_[task.resId] = pendingResCounts_.value(task.resId, 0) + 1;

			totalCount_++;
			hadActiveWork_ = true;
			doneFadeTimer_ = 0.0;

			// Insert sorted by priority (highest at front)
			auto it = pendingWorkerTasks_.begin();
			while (it != pendingWorkerTasks_.end() && it->priority >= task.priority)
				++it;
			pendingWorkerTasks_.insert(it, std::move(task));
		}
		cv_.notify_one();
		UpdateTaskbarProgress();
	}

	bool AsyncLoader::QueueProjectLoad(ScopeAny self, const StringType& fn)
	{
		if (fn == /*""*/ STR(0) || !file_exists_lib(fn))
			return false;

		// Cancel any currently running loads before opening a new project
		CancelAll(self, false);

		// Immediately transition out of startup screen so the user can look around while it loads
		if (global::_app && global::_app->window_state == /*"startup"*/ STR(27))
			global::_app->window_state = /*""*/ STR(0);

		WorkerTask task;
		task.kind = TaskKind::ProjectPrep;
		task.priority = 100;
		task.srcPath = fn.QStr();
		task.displayName = QFileInfo(task.srcPath).fileName();
		PushWorkerTask(std::move(task));
		return true;
	}

	bool AsyncLoader::QueueAssetLoad(ScopeAny self, const StringType& fn)
	{
		if (fn == /*""*/ STR(0) || !file_exists_lib(fn))
			return false;

		WorkerTask task;
		task.kind = TaskKind::AssetPrep;
		task.priority = 90;
		task.srcPath = fn.QStr();
		task.saveFolder = global::_app ? global::_app->project_folder.QStr() : QString();
		task.displayName = QFileInfo(task.srcPath).fileName();
		PushWorkerTask(std::move(task));
		return true;
	}

	bool AsyncLoader::QueueResourceLoad(IntType resId, BoolType reload, const StringType& loadFolder, const StringType& saveFolder)
	{
		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
			return false;

		obj_resource* res = ObjType(obj_resource, resId);
		const IntType resType = (IntType)res->type;
		const QString fname = res->filename.ToStr().QStr();
		QString fullPath;
		if (QDir::isAbsolutePath(fname))
			fullPath = fname;
		else
			fullPath = loadFolder.QStr() + "/" + fname;

		const bool externalMesh = (resType == e_res_type_MODEL) && IsExternalMesh(fullPath);

		// Legacy block sheet conversion requires GPU surfaces, keep tiny legacy path safe via Font/Image or sync
		if (resType == e_res_type_LEGACY_BLOCK_SHEET)
			return false;

		res->ready = false;

		WorkerTask task;
		task.resId = resId;
		task.resType = resType;
		task.reload = reload;
		task.externalMesh = externalMesh;
		task.srcPath = fullPath;
		task.loadFolder = loadFolder.QStr();
		task.saveFolder = saveFolder.QStr();
		task.filename = fname;
		task.displayName = QFileInfo(fname).fileName();
		if (task.displayName.isEmpty())
			task.displayName = res->display_name.ToStr().QStr();

		switch (resType)
		{
			case e_res_type_PACK:
			case e_res_type_PACK_UNZIPPED:
				task.kind = TaskKind::PackResource;
				task.priority = 60;
				break;
			case e_res_type_SKIN:
			case e_res_type_DOWNLOADED_SKIN:
			case e_res_type_ITEM_SHEET:
			case e_res_type_BLOCK_SHEET:
			case e_res_type_PARTICLE_SHEET:
			case e_res_type_TEXTURE:
				task.kind = TaskKind::ImageResource;
				task.priority = 50;
				break;
			case e_res_type_FONT:
				task.kind = TaskKind::FontResource;
				task.priority = 45;
				break;
			case e_res_type_MODEL:
				task.kind = TaskKind::ModelResource;
				task.priority = 40;
				break;
			case e_res_type_SCENERY:
			case e_res_type_FROM_WORLD:
				task.kind = TaskKind::SceneryResource;
				task.priority = 30;
				break;
			case e_res_type_SOUND:
				task.kind = TaskKind::AudioResource;
				task.priority = 20;
				break;
			default:
				res->ready = true;
				return false;
		}

		PushWorkerTask(std::move(task));
		return true;
	}

	bool AsyncLoader::CopyFileToFolderIfNeeded(const QString& srcPath, const QString& saveFolder, const QString& filename)
	{
		if (srcPath.isEmpty() || saveFolder.isEmpty() || filename.isEmpty())
			return true;
		QFileInfo srcInfo(srcPath);
		if (!srcInfo.exists())
			return false;
		QString dstPath = QDir(saveFolder).filePath(QFileInfo(filename).fileName());
		QFileInfo dstInfo(dstPath);
		if (srcInfo.absoluteFilePath() == dstInfo.absoluteFilePath())
			return true;
		if (dstInfo.exists())
			return true;
		QDir().mkpath(dstInfo.absolutePath());
		return QFile::copy(srcPath, dstPath);
	}

	void AsyncLoader::PredecodeModelCompanionImages(const QString& modelPath, QVector<QPair<QString, QImage>>& outImages, std::atomic<bool>* cancelFlag)
	{
		QFileInfo fi(modelPath);
		QDir baseDir = fi.absoluteDir();
		QStringList searchDirs;
		searchDirs << baseDir.absolutePath();
		static const char* kSubDirs[] = { "textures", "Textures", "tex", "Tex", "maps", "Maps" };
		for (const char* sub : kSubDirs)
		{
			QString p = baseDir.filePath(sub);
			if (QDir(p).exists())
				searchDirs << p;
		}

		size_t totalBytes = 0;
		const size_t maxBytes = 96ull * 1024ull * 1024ull;
		int decodedCount = 0;
		const int maxImages = 48;

		for (const QString& dirPath : searchDirs)
		{
			QDir d(dirPath);
			const QFileInfoList files = d.entryInfoList(QDir::Files | QDir::Readable);
			for (const QFileInfo& f : files)
			{
				if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
					return;
				if (decodedCount >= maxImages || totalBytes >= maxBytes)
					return;
				const QString ext = f.suffix().toLower();
				if (!IsDecodableImageExtension(ext))
					continue;
				QImage img = LoadImageQuiet(f.absoluteFilePath());
				if (img.isNull())
					continue;
				if (img.format() != QImage::Format_RGBA8888)
					img = img.convertToFormat(QImage::Format_RGBA8888);
				totalBytes += (size_t)img.sizeInBytes();
				outImages.append({ f.absoluteFilePath(), img });
				decodedCount++;
			}
		}
	}

	void AsyncLoader::PredecodePackImages(const QString& packDir, QVector<QPair<QString, QImage>>& outImages, std::atomic<bool>* cancelFlag)
	{
		QString texRoot = QDir(packDir).filePath("assets/minecraft/textures");
		if (!QDir(texRoot).exists())
			return;
		size_t totalBytes = 0;
		const size_t maxBytes = 96ull * 1024ull * 1024ull;
		int decodedCount = 0;
		const int maxImages = 300;

		QDirIterator it(texRoot, QStringList() << "*.png", QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
				return;
			if (decodedCount >= maxImages || totalBytes >= maxBytes)
				break;
			QString filePath = it.next();
			QImage img = LoadImageQuiet(filePath);
			if (img.isNull())
				continue;
			if (img.format() != QImage::Format_RGBA8888)
				img = img.convertToFormat(QImage::Format_RGBA8888);
			totalBytes += (size_t)img.sizeInBytes();
			outImages.append({ filePath, img });
			decodedCount++;
		}
	}

	void AsyncLoader::WorkerLoop()
	{
		while (true)
		{
			WorkerTask task;
			{
				std::unique_lock<std::mutex> lock(mutex_);
				cv_.wait(lock, [&]() { return stopping_ || !pendingWorkerTasks_.empty(); });
				if (stopping_)
					return;
				task = std::move(pendingWorkerTasks_.front());
				pendingWorkerTasks_.pop_front();

				// Mark active in trackedItems_
				for (UIItemInfo& item : trackedItems_)
				{
					if (item.id == task.id)
					{
						item.active = true;
						item.progress = 0.15;
						item.status = task.activeStatus;
						break;
					}
				}
			}

			// Skip stale tasks immediately
			if (task.generation != generation_.load(std::memory_order_acquire) ||
				(task.cancelFlag && task.cancelFlag->load(std::memory_order_relaxed)))
				continue;

			WorkerResult result = ExecuteWorkerTask(task);

			if (task.generation != generation_.load(std::memory_order_acquire) || result.cancelled)
			{
				if (!result.tempExtractDir.isEmpty())
					CleanupTempDir(result.tempExtractDir);
				continue;
			}

			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (stopping_ || task.generation != generation_.load(std::memory_order_acquire))
				{
					if (!result.tempExtractDir.isEmpty())
						CleanupTempDir(result.tempExtractDir);
					continue;
				}
				for (UIItemInfo& item : trackedItems_)
				{
					if (item.id == task.id)
					{
						item.progress = (task.kind == TaskKind::SceneryResource || task.kind == TaskKind::PackResource) ? 0.35 : 0.85;
						break;
					}
				}
				completedWorkerResults_.push_back(std::move(result));
			}
		}
	}

	AsyncLoader::WorkerResult AsyncLoader::ExecuteWorkerTask(const WorkerTask& task)
	{
		WorkerResult res;
		res.id = task.id;
		res.generation = task.generation;
		res.kind = task.kind;
		res.resId = task.resId;
		res.resType = task.resType;
		res.reload = task.reload;
		res.externalMesh = task.externalMesh;
		res.srcPath = task.srcPath;
		res.effectivePath = task.srcPath;
		res.resolvedFilename = task.filename;
		res.loadFolder = task.loadFolder;
		res.saveFolder = task.saveFolder;
		res.displayName = task.displayName;

		auto isCancelled = [&]() -> bool {
			return (task.cancelFlag && task.cancelFlag->load(std::memory_order_relaxed)) ||
				(task.generation != generation_.load(std::memory_order_acquire));
		};

		switch (task.kind)
		{
			case TaskKind::ProjectPrep:
			{
				QString projPath = task.srcPath;
				QFileInfo fi(projPath);
				const QString ext = "." + fi.suffix().toLower();
				if (ext == ".zip")
				{
					QString extractDir = MakeUniqueTempSubdir(unzipBaseDir_, "proj", task.id);
					res.tempExtractDir = extractDir;
					const int uz = UnzipArchiveQt(projPath, extractDir, task.cancelFlag.get());
					if (uz == -2 || isCancelled()) { res.cancelled = true; return res; }
					if (uz < 0)
					{
						res.errorKey = "erroropenprojectzip";
						return res;
					}
					static const QStringList kProjExts = { ".miproject", ".mproj", ".mani" };
					QString found = FindFileInDirByExtensions(extractDir, kProjExts);
					if (found.isEmpty())
						found = FindFileInDirByExtensions(QDir(extractDir).filePath(fi.completeBaseName()), kProjExts);
					if (found.isEmpty())
					{
						QDir ed(extractDir);
						for (const QFileInfo& sub : ed.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
						{
							found = FindFileInDirByExtensions(sub.absoluteFilePath(), kProjExts);
							if (!found.isEmpty())
								break;
						}
					}
					if (found.isEmpty())
					{
						res.errorKey = "erroropenprojectzip";
						return res;
					}
					projPath = found;
				}

				if (isCancelled()) { res.cancelled = true; return res; }
				res.effectivePath = projPath;
				QFileInfo pfi(projPath);
				const QString pext = "." + pfi.suffix().toLower();
				const bool isJsonProj = (pext == ".miproject" || pext.contains(".backup"));
				res.isLegacy = !isJsonProj;

				QFile f(projPath);
				if (!f.open(QIODevice::ReadOnly))
				{
					res.errorKey = "errorfilecorrupted";
					return res;
				}
				QByteArray bytes = f.readAll();
				f.close();
				if (isCancelled()) { res.cancelled = true; return res; }

				if (isJsonProj)
				{
					QJsonParseError err;
					res.jsonDoc = QJsonDocument::fromJson(StripUtf8Bom(bytes), &err);
					if (err.error != QJsonParseError::NoError || !res.jsonDoc.isObject())
					{
						res.errorKey = "errorfilecorrupted";
						return res;
					}
				}
				else
				{
					res.rawBytes = std::move(bytes);
				}

				// Pre-decode thumbnail if present
				QString thumbPath = pfi.absoluteDir().filePath("thumbnail.png");
				if (QFile::exists(thumbPath))
				{
					QImage thumb = LoadImageQuiet(thumbPath);
					if (!thumb.isNull())
						res.thumbnailImage = thumb.convertToFormat(QImage::Format_RGBA8888);
				}
				res.ok = true;
				break;
			}

			case TaskKind::AssetPrep:
			{
				QString assetPath = task.srcPath;
				QFileInfo fi(assetPath);
				QString ext = "." + fi.suffix().toLower();
				if (ext == ".zip")
				{
					QString extractDir = MakeUniqueTempSubdir(unzipBaseDir_, "asset", task.id);
					res.tempExtractDir = extractDir;
					const int uz = UnzipArchiveQt(assetPath, extractDir, task.cancelFlag.get());
					if (uz == -2 || isCancelled()) { res.cancelled = true; return res; }
					if (uz < 0)
					{
						res.errorKey = "erroropenassetzip";
						return res;
					}
					QString found = FindFirstAssetInUnzipDir(extractDir);
					if (!found.isEmpty())
					{
						assetPath = found;
						ext = "." + QFileInfo(assetPath).suffix().toLower();
					}
					else if (QDir(QDir(extractDir).filePath("assets")).exists())
					{
						res.isZipPack = true;
						res.effectivePath = task.srcPath;
						res.ok = true;
						return res;
					}
					else
					{
						res.errorKey = "erroropenassetzip";
						return res;
					}
				}

				res.effectivePath = assetPath;
				if (ext == ".miobject" || ext == ".miparticles" || ext == ".miproject")
				{
					QFile f(assetPath);
					if (!f.open(QIODevice::ReadOnly))
					{
						res.errorKey = "errorfilecorrupted";
						return res;
					}
					QByteArray bytes = f.readAll();
					f.close();
					if (isCancelled()) { res.cancelled = true; return res; }
					QJsonParseError err;
					res.jsonDoc = QJsonDocument::fromJson(StripUtf8Bom(bytes), &err);
					if (err.error != QJsonParseError::NoError || !res.jsonDoc.isObject())
					{
						res.errorKey = "errorfilecorrupted";
						return res;
					}
					res.ok = true;
				}
				else if (ext == ".object" || ext == ".particles" || ext == ".mproj" || ext == ".mani")
				{
					QFile f(assetPath);
					if (!f.open(QIODevice::ReadOnly))
					{
						res.errorKey = "errorfilecorrupted";
						return res;
					}
					res.rawBytes = f.readAll();
					res.isLegacy = true;
					res.ok = true;
				}
				else
				{
					// Other formats (.obj, .glb, .schematic, .mp3, .png, etc.) are dispatched on main thread
					res.ok = true;
				}
				break;
			}

			case TaskKind::ImageResource:
			{
				if (task.loadFolder != task.saveFolder)
					CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
				if (isCancelled()) { res.cancelled = true; return res; }

				QFileInfo fi(task.srcPath);
				if (!fi.exists())
				{
					res.ok = false;
					return res;
				}
				const QString ext = fi.suffix().toLower();
				if (ext == "dat" || IsVideoExtension(ext))
				{
					res.isSpecialImage = true;
					res.ok = true;
					return res;
				}
				QImage img = LoadImageQuiet(task.srcPath);
				if (isCancelled()) { res.cancelled = true; return res; }
				if (!img.isNull())
				{
					if (img.format() != QImage::Format_RGBA8888)
						img = img.convertToFormat(QImage::Format_RGBA8888);
					res.image = std::move(img);
					res.ok = true;
				}
				break;
			}

			case TaskKind::AudioResource:
			{
				if (task.loadFolder != task.saveFolder)
					CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
				if (isCancelled()) { res.cancelled = true; return res; }

				if (!QFile::exists(task.srcPath))
				{
					res.errorKey = "errorloadaudio";
					return res;
				}
				res.audio = Sound::DecodeFileToPcm(task.srcPath, task.cancelFlag.get());
				if (res.audio.cancelled || isCancelled())
				{
					res.cancelled = true;
					return res;
				}
				res.ok = res.audio.ok;
				if (!res.ok)
					res.errorKey = "errorloadaudio";
				break;
			}

			case TaskKind::ModelResource:
			{
				QString effPath = task.srcPath;
				if (task.externalMesh)
				{
					const bool isAbs = QDir::isAbsolutePath(task.filename);
					if (!task.saveFolder.isEmpty() && (isAbs || task.loadFolder != task.saveFolder))
					{
						const QString bundled = ImportMeshFiles(effPath, task.saveFolder);
						if (bundled.isEmpty())
						{
							res.errorKey = "errorloadmodel";
							return res;
						}
						res.resolvedFilename = bundled;
						effPath = QDir(task.saveFolder).filePath(bundled);
					}
					if (isCancelled()) { res.cancelled = true; return res; }
					res.effectivePath = effPath;
					PredecodeModelCompanionImages(effPath, res.predecodedImages, task.cancelFlag.get());
				}
				else
				{
					if (task.loadFolder != task.saveFolder)
						CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
					if (isCancelled()) { res.cancelled = true; return res; }
					res.effectivePath = effPath;
					// Pre-decode sibling texture referenced by .mimodel if present
					QFileInfo mfi(effPath);
					if (mfi.suffix().toLower() == "mimodel")
					{
						QFile mf(effPath);
						if (mf.open(QIODevice::ReadOnly))
						{
							QJsonDocument mdoc = QJsonDocument::fromJson(mf.readAll());
							if (mdoc.isObject())
							{
								const QString texName = mdoc.object().value("texture").toString();
								if (!texName.isEmpty())
								{
									QString texPath = mfi.absoluteDir().filePath(texName);
									if (QFile::exists(texPath))
									{
										QImage img = LoadImageQuiet(texPath);
										if (!img.isNull())
											res.predecodedImages.append({ texPath, img.convertToFormat(QImage::Format_RGBA8888) });
									}
								}
							}
						}
					}
				}
				if (isCancelled()) { res.cancelled = true; return res; }
				res.ok = QFile::exists(res.effectivePath);
				if (!res.ok)
					res.errorKey = "errorloadmodel";
				break;
			}

			case TaskKind::SceneryResource:
			{
				if (task.resType == e_res_type_SCENERY && task.loadFolder != task.saveFolder)
					CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
				if (isCancelled()) { res.cancelled = true; return res; }

				QString cachePath = task.srcPath + ".meshcache";
				if (!task.reload && QFile::exists(cachePath))
				{
					QByteArray decomp;
					if (Gzip::Decompress(cachePath, decomp) && !decomp.isEmpty())
					{
						res.rawBytes = std::move(decomp);
						res.usedMeshCache = true;
						res.ok = true;
						return res;
					}
				}
				if (isCancelled()) { res.cancelled = true; return res; }

				if (task.resType == e_res_type_FROM_WORLD)
				{
					res.ok = true;
					return res;
				}

				if (!QFile::exists(task.srcPath))
				{
					res.ok = false;
					return res;
				}
				const QString ext = "." + QFileInfo(task.srcPath).suffix().toLower();
				if (ext == ".schematic" || ext == ".schem" || ext == ".litematic" || ext == ".nbt")
				{
					QByteArray decomp;
					if (!Gzip::Decompress(task.srcPath, decomp) || decomp.isEmpty())
					{
						res.errorKey = "errorloadschematic";
						return res;
					}
					res.rawBytes = std::move(decomp);
				}
				else
				{
					QFile f(task.srcPath);
					if (!f.open(QIODevice::ReadOnly))
					{
						res.errorKey = "errorloadschematic";
						return res;
					}
					res.rawBytes = f.readAll();
				}
				if (isCancelled()) { res.cancelled = true; return res; }
				res.ok = true;
				break;
			}

			case TaskKind::PackResource:
			{
				if (task.loadFolder != task.saveFolder)
					CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
				if (isCancelled()) { res.cancelled = true; return res; }

				if (task.resType == e_res_type_PACK_UNZIPPED)
				{
					res.tempExtractDir = unzipBaseDir_;
					PredecodePackImages(res.tempExtractDir, res.predecodedImages, task.cancelFlag.get());
					res.ok = true;
				}
				else
				{
					QString extractDir = MakeUniqueTempSubdir(unzipBaseDir_, "pack", task.id);
					res.tempExtractDir = extractDir;
					const int uz = UnzipArchiveQt(task.srcPath, extractDir, task.cancelFlag.get());
					if (uz == -2 || isCancelled()) { res.cancelled = true; return res; }
					if (uz < 0)
					{
						res.errorKey = "errorunzippack";
						return res;
					}
					PredecodePackImages(extractDir, res.predecodedImages, task.cancelFlag.get());
					if (isCancelled()) { res.cancelled = true; return res; }
					res.ok = true;
				}
				break;
			}

			case TaskKind::FontResource:
			{
				if (task.loadFolder != task.saveFolder)
					CopyFileToFolderIfNeeded(task.srcPath, task.saveFolder, task.filename);
				res.ok = QFile::exists(task.srcPath);
				break;
			}
		}

		return res;
	}

	void AsyncLoader::MarkItemCompleted(uint64_t id)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (int i = 0; i < trackedItems_.size(); i++)
		{
			if (trackedItems_[i].id == id)
			{
				trackedItems_.removeAt(i);
				break;
			}
		}
		completedCount_++;
	}

	void AsyncLoader::UpdateTaskbarProgress()
	{
		if (!global::_app)
			return;
		if (IsBusy())
		{
			double prog = (totalCount_ > 0) ? std::clamp((double)completedCount_ / (double)totalCount_, 0.0, 1.0) : 0.0;
			if (!taskbarActive_)
			{
				window_taskbar_progress_state_set(IntType(2)); // TBPF_NORMAL
				taskbarActive_ = true;
			}
			window_taskbar_progress_value_set(prog);
		}
		else if (taskbarActive_)
		{
			window_taskbar_progress_state_set(IntType(0)); // TBPF_NOPROGRESS
			taskbarActive_ = false;
		}
	}

	void AsyncLoader::ResetCountersIfIdle()
	{
		if (IsBusy())
			return;
		ClearPredecodedImages();
		if (!deferredTempDirs_.isEmpty())
		{
			for (const QString& dir : deferredTempDirs_)
				CleanupTempDir(dir);
			deferredTempDirs_.clear();
		}
		if (hadActiveWork_)
		{
			doneFadeTimer_ = 1.3;
			hadActiveWork_ = false;
			smoothedProgress_ = 1.0;
			drawerOpen_ = false;
		}
		UpdateTaskbarProgress();
	}

	void AsyncLoader::RefreshAfterResourceLoaded(ScopeAny self, IntType resId, IntType resType)
	{
		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
			return;

		// Refresh templates referencing this resource
		withAll(obj_template, self->id)
		{
			if (self->model == resId)
			{
				// 1. Update template model_file / model_block_map / pattern first
				temp_update_model(ScopeAny(self));
				if (self->type == e_temp_type_BODYPART)
					temp_update_model_part(ScopeAny(self));

				// 2. Attach or rebuild model timeline parts BEFORE rebuilding shapes
				//    (otherwise tl->model_part is still null during tl_update_model_shape, leaving parts invisible!)
				bool hasUnpopulatedTimeline = false;
				withAll(obj_timeline, self->id)
				{
					if (self->temp == self.otherId && self->type == e_tl_type_MODEL && self->part_of == null_)
					{
						if (self->part_list == null_ || ds_list_size(self->part_list) == IntType(0))
							hasUnpopulatedTimeline = true;
					}
				}
				if (hasUnpopulatedTimeline || self->load_update_tree)
				{
					temp_update_model_timeline_tree(ScopeAny(self));
					self->load_update_tree = false;
				}
				else
					temp_update_model_timeline_parts(ScopeAny(self));

				// 3. Rebuild model shapes, rotation point, display name, and every referencing timeline
				temp_update_model_shape(ScopeAny(self));
				temp_update_rot_point(ScopeAny(self));
				temp_update_display_name(ScopeAny(self));

				withAll(obj_timeline, self->id)
				{
					if (self->temp == self.otherId)
					{
						tl_update_model_shape(ScopeAny(self));
						tl_update_value_types(ScopeAny(self));
						tl_update_values(ScopeAny(self));
						tl_update_type_name(ScopeAny(self));
						tl_update_display_name(ScopeAny(self));
						self->update_matrix = true;
					}
				}
			}
			if (self->scenery == resId)
			{
				temp_update_display_name(ScopeAny(self));
				temp_update_rot_point(ScopeAny(self));
				withAll(obj_timeline, self->id)
				{
					if (self->temp == self.otherId || (self->part_of != null_ && instance_exists(self->part_of) && idVar(self->part_of, temp) == self.otherId))
					{
						if (self->part_of != null_)
							tl_update_scenery_part(ScopeAny(self));
						self->update_matrix = true;
					}
				}
			}
			if (self->model_tex == resId || self->model_tex_material == resId || self->model_tex_normal == resId)
			{
				temp_update_model_shape(ScopeAny(self));
				if (self->pattern_type != /*""*/ STR(0))
					array_add(VarType::CreateRef(global::pattern_update), self->id);
				temp_update_armor(self->id);
			}
			if (self->shape_tex == resId || self->shape_tex_material == resId || self->shape_tex_normal == resId)
			{
				temp_update_shape(ScopeAny(self));
				temp_update_display_name(ScopeAny(self));
			}
			if (self->item_tex == resId || self->item_tex_material == resId || self->item_tex_normal == resId)
			{
				render_generate_item(ScopeAny(self));
			}
			if (self->block_tex == resId || self->block_tex_material == resId || self->block_tex_normal == resId)
			{
				if (self->type == e_temp_type_BLOCK)
					temp_update_block(ScopeAny(self));
				temp_update_display_name(ScopeAny(self));
			}
			if (self->text_font == resId)
			{
				withAll(obj_timeline, self->id)
				{
					if (self->temp == self.otherId && self->type == e_tl_type_TEXT)
						tl_update_values(ScopeAny(self));
				}
			}
		}

		// Refresh particle types referencing this resource
		if (resType == e_res_type_PARTICLE_SHEET || resType == e_res_type_TEXTURE || resType == e_res_type_PACK)
		{
			withAll(obj_particle_type, self->id)
			{
				if (self->sprite_tex == resId || self->sprite_template_tex == resId)
					ptype_update_sprite_vbuffers(ScopeAny(self));
			}
		}

		// Refresh workbench preview for models, textures, items, shapes, and scenery
		if (global::_app && instance_exists(global::_app->bench_settings))
		{
			withOne(obj_bench_settings, global::_app->bench_settings, self->id)
			{
				bool benchUpdated = false;
				if (self->model == resId)
				{
					temp_update_model(ScopeAny(self));
					temp_update_model_shape(ScopeAny(self));
					if (instance_exists(self->preview))
					{
						withOne(obj_preview, self->preview, self->id)
							preview_reset_view(ScopeAny(self));
					}
					benchUpdated = true;
				}
				if (self->model_tex == resId || self->model_tex_material == resId || self->model_tex_normal == resId)
				{
					temp_update_model_shape(ScopeAny(self));
					benchUpdated = true;
				}
				if (self->shape_tex == resId || self->shape_tex_material == resId || self->shape_tex_normal == resId)
				{
					temp_update_shape(ScopeAny(self));
					benchUpdated = true;
				}
				if (self->item_tex == resId || self->item_tex_material == resId || self->item_tex_normal == resId)
				{
					render_generate_item(ScopeAny(self));
					benchUpdated = true;
				}
				if (self->scenery == resId)
				{
					temp_update_rot_point(ScopeAny(self));
					benchUpdated = true;
				}
				if (benchUpdated && instance_exists(self->preview))
					ObjType(obj_preview, self->preview)->update = true;
			}
		}

		// Refresh scenery animation timelines if needed
		if (resType == e_res_type_SCENERY || resType == e_res_type_FROM_WORLD)
		{
			withAll(obj_timeline, self->id)
			{
				if (self->type == e_temp_type_SCENERY && self->temp != null_ && instance_exists(self->temp) &&
					idVar(self->temp, scenery) == resId && self->scenery_animate)
				{
					tl_animate_scenery(self);
				}
			}
		}

		// Refresh timeline-level font & texture overrides
		if (resType == e_res_type_FONT || resType == e_res_type_TEXTURE || resType == e_res_type_SKIN ||
			resType == e_res_type_DOWNLOADED_SKIN || resType == e_res_type_PACK)
		{
			withAll(obj_timeline, self->id)
			{
				if (self->type == e_tl_type_TEXT && resType == e_res_type_FONT)
					tl_update_values(ScopeAny(self));
				else if (self->glint_tex == resId ||
					self->value_default.Value(e_value_TEXTURE_OBJ) == resId ||
					self->value_default.Value(e_value_TEXTURE_MATERIAL_OBJ) == resId ||
					self->value_default.Value(e_value_TEXTURE_NORMAL_OBJ) == resId)
				{
					tl_update_values(ScopeAny(self));
				}
			}
		}

		// Refresh background textures
		if (global::_app)
		{
			if (global::_app->background_ground_tex == resId)
				background_ground_update_texture(self);
			if (global::_app->background_ground_tex_material == resId)
				background_ground_update_texture_material(self);
			if (global::_app->background_ground_tex_normal == resId)
				background_ground_update_texture_normal(self);
			if (global::_app->background_sky_clouds_tex == resId)
				background_sky_update_clouds(self);

			if (instance_exists(global::_app->lib_preview))
				ObjType(obj_preview, global::_app->lib_preview)->update = true;
			if (instance_exists(global::_app->res_preview))
				ObjType(obj_preview, global::_app->res_preview)->update = true;
			if (instance_exists(global::_app->bench_settings) &&
				instance_exists(ObjType(obj_bench_settings, global::_app->bench_settings)->preview))
				ObjType(obj_preview, ObjType(obj_bench_settings, global::_app->bench_settings)->preview)->update = true;

			global::_app->history_resource_update = true;
		}

		tl_update_length();
		tl_update_list(self);
		tl_update_matrix(self);
		global::render_samples = -IntType(1);
		render_invalidate_shadow_cache();
	}

	void AsyncLoader::Step(ScopeAny self)
	{
		// Advance done fade-out timer when idle
		if (!IsBusy())
		{
			if (doneFadeTimer_ > 0.0)
			{
				doneFadeTimer_ = std::max(0.0, doneFadeTimer_ - (double)global::delta / 60.0);
				if (doneFadeTimer_ <= 0.0)
				{
					totalCount_ = 0;
					completedCount_ = 0;
					smoothedProgress_ = 0.0;
				}
			}
			return;
		}

		spinnerAngle_ = std::fmod(spinnerAngle_ + 6.0 * (double)global::delta, 360.0);

		QElapsedTimer frameTimer;
		frameTimer.start();

		const uint64_t curGen = generation_.load(std::memory_order_acquire);
		int unitsDone = 0;

		// 1. Drain completed worker results within time budget
		while (unitsDone == 0 || frameTimer.elapsed() < kMainThreadBudgetMs)
		{
			WorkerResult result;
			bool hasResult = false;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (!completedWorkerResults_.empty())
				{
					result = std::move(completedWorkerResults_.front());
					completedWorkerResults_.pop_front();
					hasResult = true;
				}
			}
			if (!hasResult)
				break;

			if (result.generation != curGen)
			{
				if (!result.tempExtractDir.isEmpty())
					CleanupTempDir(result.tempExtractDir);
				continue;
			}

			FinalizeWorkerResult(self, std::move(result));
			unitsDone++;

			// Models & project loads are heavier — yield to render frame after one so viewport stays smooth
			if (frameTimer.elapsed() >= kMainThreadBudgetMs)
				break;
		}

		// 2. Start & step active scenery build (at most 1 scenery uses global::mc_builder at once)
		if (!activeScenery_)
		{
			WorkerResult nextScenery;
			bool hasScenery = false;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (!queuedSceneryResults_.empty())
				{
					nextScenery = std::move(queuedSceneryResults_.front());
					queuedSceneryResults_.pop_front();
					hasScenery = true;
				}
			}
			if (hasScenery)
			{
				if (nextScenery.generation == curGen)
					StartStagedScenery(self, std::move(nextScenery));
				else if (!nextScenery.tempExtractDir.isEmpty())
					CleanupTempDir(nextScenery.tempExtractDir);
			}
		}
		if (activeScenery_ && (unitsDone == 0 || frameTimer.elapsed() < kMainThreadBudgetMs))
		{
			StepActiveScenery(self);
			unitsDone++;
		}

		// 3. Start & step active pack build (at most 1 pack uses global::load_assets_dir at once)
		if (!activePack_)
		{
			WorkerResult nextPack;
			bool hasPack = false;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (!queuedPackResults_.empty())
				{
					nextPack = std::move(queuedPackResults_.front());
					queuedPackResults_.pop_front();
					hasPack = true;
				}
			}
			if (hasPack)
			{
				if (nextPack.generation == curGen)
					StartStagedPack(self, std::move(nextPack));
				else if (!nextPack.tempExtractDir.isEmpty())
					CleanupTempDir(nextPack.tempExtractDir);
			}
		}
		if (activePack_ && (unitsDone == 0 || frameTimer.elapsed() < kMainThreadBudgetMs))
		{
			StepActivePack(self);
			unitsDone++;
		}

		// Smooth progress interpolation for the bar
		double targetProg = 0.0;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			double partial = 0.0;
			for (const UIItemInfo& item : trackedItems_)
				partial += std::clamp(item.progress, 0.0, 0.99);
			if (totalCount_ > 0)
				targetProg = std::clamp(((double)completedCount_ + partial) / (double)totalCount_, 0.0, 1.0);
		}
		smoothedProgress_ += (targetProg - smoothedProgress_) * std::min(1.0, 0.25 * (double)global::delta);

		UpdateTaskbarProgress();
		ResetCountersIfIdle();
	}

	void AsyncLoader::FinalizeWorkerResult(ScopeAny self, WorkerResult&& res)
	{
		// Move pre-decoded images into main-thread cache before running finalizer
		for (const auto& pair : res.predecodedImages)
			PutPredecodedImage(pair.first, pair.second);
		res.predecodedImages.clear();

		switch (res.kind)
		{
			case TaskKind::ProjectPrep:
				FinalizeProjectPrep(self, std::move(res));
				return;
			case TaskKind::AssetPrep:
				FinalizeAssetPrep(self, std::move(res));
				return;
			case TaskKind::ImageResource:
				FinalizeImageResource(self, std::move(res));
				return;
			case TaskKind::AudioResource:
				FinalizeAudioResource(self, std::move(res));
				return;
			case TaskKind::ModelResource:
				FinalizeModelResource(self, std::move(res));
				return;
			case TaskKind::FontResource:
				FinalizeFontResource(self, std::move(res));
				return;
			case TaskKind::SceneryResource:
			{
				std::lock_guard<std::mutex> lock(mutex_);
				queuedSceneryResults_.push_back(std::move(res));
				return;
			}
			case TaskKind::PackResource:
			{
				std::lock_guard<std::mutex> lock(mutex_);
				queuedPackResults_.push_back(std::move(res));
				return;
			}
		}
	}

	void AsyncLoader::FinalizeProjectPrep(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		if (!res.ok)
		{
			if (!res.errorKey.isEmpty())
				error(StringType(res.errorKey));
			CleanupTempDir(res.tempExtractDir);
			MarkItemCompleted(taskId);
			return;
		}

		const StringType fn = StringType(res.effectivePath);
		const StringType origName = filename_new_ext(filename_name(StringType(res.srcPath)), /*""*/ STR(0));
		IntType rootmap = null_;
		IntType buf = null_;

		if (!res.isLegacy)
		{
			log({ /*"Opening project"*/ STR(2290), fn });
			rootmap = json_load_from_doc(res.jsonDoc);
			if (!ds_map_valid(rootmap))
			{
				error(/*"errorfilecorrupted"*/ STR(2379));
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			if (!is_real(DsMap(rootmap).Value(/*"format"*/ STR(104))))
			{
				error(/*"errorfilecorrupted"*/ STR(2379));
				ds_map_destroy(rootmap);
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			global::load_format = DsMap(rootmap).Value(/*"format"*/ STR(104));
			if (global::load_format > project_format)
			{
				error(/*"erroropenprojectnewer"*/ STR(2718));
				ds_map_destroy(rootmap);
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			else if (global::load_format < e_project_FORMAT_110_PRE_1)
			{
				error(/*"errorfilecorrupted"*/ STR(2379));
				ds_map_destroy(rootmap);
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
		}
		else
		{
			log({ /*"Opening legacy project"*/ STR(2291), fn });
			if (!project_load_legacy_start(fn))
			{
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			buf = global::buffer_current;
		}

		// Reset previous project WITHOUT cancelling our active async project load
		preservingProjectReset_ = true;
		project_reset(self);
		preservingProjectReset_ = false;
		project_reset_loaded(self);

		global::_app->project_file = filename_new_ext(fn, /*".miproject"*/ STR(810));
		global::_app->project_folder = filename_dir(fn);
		global::_app->project_name = origName;
		global::save_folder = global::_app->project_folder;
		global::load_folder = filename_dir(fn);

		if (!res.isLegacy)
		{
			project_load_project(self, DsMap(rootmap).Value(/*"project"*/ STR(632)));
			project_load_render(self, DsMap(rootmap).Value(/*"render"*/ STR(14)));
			project_load_background(self, DsMap(rootmap).Value(/*"background"*/ STR(503)));
			project_load_objects(rootmap);
			project_load_markers(DsMap(rootmap).Value(/*"markers"*/ STR(2292)));
			ds_map_destroy(rootmap);
		}
		else
		{
			global::buffer_current = buf;
			if (global::load_format >= e_project_FORMAT_100_DEMO_2)
			{
				project_load_legacy_project(self);
				project_load_legacy_objects();
				project_load_legacy_background(self);
				project_load_legacy_work_camera(self);
			}
			else
				project_load_legacy_beta(self, true);
			buffer_delete(global::buffer_current);
		}

		if (sprite_exists(global::_app->project_thumbnail_image))
		{
			BoolType usedByRecent = false;
			withAll(obj_recent, self->id)
			{
				if (self->thumbnail == global::_app->project_thumbnail_image)
					usedByRecent = true;
			}
			if (!usedByRecent)
				texture_free(global::_app->project_thumbnail_image);
			global::_app->project_thumbnail_image = null_;
		}
		if (!res.thumbnailImage.isNull())
			global::_app->project_thumbnail_image = texture_create_from_image(res.thumbnailImage);

		project_load_find_save_ids(self, true);
		project_load_update(self);
		anim_layers_finish_load(self);
		project_reset_loaded(self);
		log({ /*"Project loaded"*/ STR(2294) });
		global::_app->recent_add_wait = IntType(1);
		global::render_samples = -IntType(1);
		render_invalidate_shadow_cache();

		if (!res.tempExtractDir.isEmpty())
			deferredTempDirs_.append(res.tempExtractDir);

		MarkItemCompleted(taskId);
	}

	void AsyncLoader::FinalizeAssetPrep(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		if (!res.ok)
		{
			if (!res.errorKey.isEmpty())
				error(StringType(res.errorKey));
			CleanupTempDir(res.tempExtractDir);
			MarkItemCompleted(taskId);
			return;
		}

		if (res.isZipPack)
		{
			action_res_pack_load(self, StringType(res.srcPath));
			CleanupTempDir(res.tempExtractDir);
			MarkItemCompleted(taskId);
			return;
		}

		const StringType fn = StringType(res.effectivePath);
		const StringType ext = string_lower(filename_ext(fn));

		// Non-JSON/non-legacy asset files dispatch to their normal async-enabled loaders
		if (ext == StringType(".schem") || ext == StringType(".litematic") || ext == /*".schematic"*/ STR(816) || ext == /*".nbt"*/ STR(817) || ext == /*".blocks"*/ STR(818))
		{
			if (!res.tempExtractDir.isEmpty())
				deferredTempDirs_.append(res.tempExtractDir);
			action_lib_scenery_load(self, fn);
			MarkItemCompleted(taskId);
			return;
		}
		if (ext == StringType(".obj") || ext == StringType(".gltf") || ext == StringType(".glb") || ext == StringType(".bbmodel") || ext == StringType(".fbx") || ext == /*".mimodel"*/ STR(820) || ext == /*".json"*/ STR(821))
		{
			if (!res.tempExtractDir.isEmpty())
				deferredTempDirs_.append(res.tempExtractDir);
			action_res_model_load(self, fn);
			MarkItemCompleted(taskId);
			return;
		}
		if (ext == /*".mp3"*/ STR(823) || ext == /*".wav"*/ STR(824) || ext == /*".ogg"*/ STR(825) || ext == /*".flac"*/ STR(826) || ext == /*".wma"*/ STR(827) || ext == /*".m4a"*/ STR(828))
		{
			if (!res.tempExtractDir.isEmpty())
				deferredTempDirs_.append(res.tempExtractDir);
			action_res_sound_load(self, fn);
			MarkItemCompleted(taskId);
			return;
		}
		if (ext == /*".ttf"*/ STR(830))
		{
			if (!res.tempExtractDir.isEmpty())
				deferredTempDirs_.append(res.tempExtractDir);
			action_res_font_load(self, fn);
			MarkItemCompleted(taskId);
			return;
		}
		if (ext == /*".miframes"*/ STR(35) || ext == /*".keyframes"*/ STR(815))
		{
			action_tl_keyframes_load(self, fn);
			CleanupTempDir(res.tempExtractDir);
			MarkItemCompleted(taskId);
			return;
		}
		if (ext == /*".png"*/ STR(10) || ext == /*".jpg"*/ STR(832) || ext == /*".jpeg"*/ STR(833) || ext == /*".dat"*/ STR(834) ||
			ext == StringType(".mp4") || ext == StringType(".webm") || ext == StringType(".mov") || ext == StringType(".avi") || ext == StringType(".mkv") || ext == StringType(".gif"))
		{
			if (!res.tempExtractDir.isEmpty())
				deferredTempDirs_.append(res.tempExtractDir);
			ds_list_add({ ObjType(obj_popup, global::_app->popup_importimage)->filenames, fn });
			popup_importimage_show(self, DsList(ObjType(obj_popup, global::_app->popup_importimage)->filenames).Value(IntType(0)));
			MarkItemCompleted(taskId);
			return;
		}

		// .miobject / .miparticles / .miproject / legacy .object — validate BEFORE pushing undo history
		IntType rootmap = null_;

		if (!res.isLegacy)
		{
			rootmap = json_load_from_doc(res.jsonDoc);
			if (!ds_map_valid(rootmap) || !is_real(DsMap(rootmap).Value(/*"format"*/ STR(104))))
			{
				if (ds_map_valid(rootmap))
					ds_map_destroy(rootmap);
				error(/*"errorfilecorrupted"*/ STR(2379));
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			global::load_format = DsMap(rootmap).Value(/*"format"*/ STR(104));
			if (global::load_format > project_format)
			{
				error(/*"erroropenprojectnewer"*/ STR(2718));
				ds_map_destroy(rootmap);
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
			else if (global::load_format < e_project_FORMAT_110_PRE_1)
			{
				error(/*"errorfilecorrupted"*/ STR(2379));
				ds_map_destroy(rootmap);
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
		}
		else
		{
			if (!project_load_legacy_start(fn))
			{
				CleanupTempDir(res.tempExtractDir);
				MarkItemCompleted(taskId);
				return;
			}
		}

		IntType hobj = history_set(self, ID_asset_load);

		project_reset_loaded(self);
		global::save_folder = global::_app->project_folder;
		global::load_folder = filename_dir(fn);

		if (ext == /*".miproject"*/ STR(810) || ext == /*".miobject"*/ STR(808))
		{
			project_load_objects(rootmap);
			project_load_find_save_ids(self);
			project_load_update(self);
			ds_map_destroy(rootmap);
		}
		else if (ext == /*".object"*/ STR(811))
		{
			project_load_legacy_objects();
			project_load_find_save_ids(self);
			project_load_update(self);
			buffer_delete(global::buffer_current);
		}
		else if (ext == /*".miparticles"*/ STR(809))
		{
			IntType temp = (new obj_template)->id;
			withOne(obj_template, temp, self->id)
			{
				self->loaded = true;
				self->load_id = self->save_id;
				DsMap(global::save_id_map)[self->load_id] = self->load_id;
				self->type = e_temp_type_PARTICLE_SPAWNER;
				project_load_particles(ScopeAny(self), DsMap(rootmap).Value(/*"particles"*/ STR(495)));
				sortlist_add(global::_app->lib_list, self->id);
			}
			project_load_objects(rootmap);
			project_load_find_save_ids(self);
			withOne(obj_template, temp, self->id)
				withOne(obj_timeline, temp_animate(ScopeAny(self)), self->id)
					self->loaded = true;
			project_load_update(self);
			ds_map_destroy(rootmap);
		}
		else if (ext == /*".particles"*/ STR(812))
		{
			IntType temp = (new obj_template)->id;
			withOne(obj_template, temp, self->id)
			{
				self->loaded = true;
				self->load_id = self->save_id;
				DsMap(global::save_id_map)[self->load_id] = self->load_id;
				self->type = e_temp_type_PARTICLE_SPAWNER;
				project_load_legacy_particles(ScopeAny(self));
				sortlist_add(global::_app->lib_list, self->id);
			}
			project_load_legacy_objects();
			project_load_find_save_ids(self);
			withOne(obj_template, temp, self->id)
				withOne(obj_timeline, temp_animate(ScopeAny(self)), self->id)
					self->loaded = true;
			project_load_update(self);
			buffer_delete(global::buffer_current);
		}
		else if (ext == /*".mproj"*/ STR(813))
		{
			withOne(obj_data, (new obj_data)->id, self->id)
			{
				project_load_legacy_project(ScopeAny(self));
				instance_destroy(ScopeAny(self));
			}
			project_load_legacy_objects();
			project_load_find_save_ids(self);
			project_load_update(self);
			buffer_delete(global::buffer_current);
		}
		else if (ext == /*".mani"*/ STR(814))
		{
			project_load_legacy_beta(self, false);
			project_load_find_save_ids(self);
			project_load_update(self);
			buffer_delete(global::buffer_current);
		}
		else if (rootmap != null_ && ds_map_valid(rootmap))
		{
			ds_map_destroy(rootmap);
		}

		if (hobj != null_ && instance_exists(hobj))
		{
			withOne(obj_history, hobj, self->id)
			{
				self->filename = fn;
				history_save_loaded(self);
			}
		}
		project_reset_loaded(self);
		tl_update_length();
		tl_update_list(self);
		tl_update_matrix(self);
		global::render_samples = -IntType(1);
		render_invalidate_shadow_cache();

		if (!res.tempExtractDir.isEmpty())
			deferredTempDirs_.append(res.tempExtractDir);

		MarkItemCompleted(taskId);
	}

	void AsyncLoader::FinalizeImageResource(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			int cnt = pendingResCounts_.value(resId, 0) - 1;
			if (cnt <= 0) pendingResCounts_.remove(resId);
			else pendingResCounts_[resId] = cnt;
		}

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			MarkItemCompleted(taskId);
			return;
		}

		// Store decoded QImage in cache so res_load_player_skin / texture_create_square / texture_create grab it instantaneously!
		if (!res.image.isNull())
			PutPredecodedImage(res.effectivePath, res.image);

		StringType prevLoad = global::load_folder;
		StringType prevSave = global::save_folder;
		global::load_folder = StringType(res.loadFolder);
		global::save_folder = StringType(res.saveFolder);

		syncResLoadDepth_++;
		withOne(obj_resource, resId, self->id)
		{
			res_load(ScopeAny(self), res.reload);
			self->ready = true;
		}
		syncResLoadDepth_--;

		global::load_folder = prevLoad;
		global::save_folder = prevSave;

		RefreshAfterResourceLoaded(self, resId, res.resType);
		MarkItemCompleted(taskId);
	}

	void AsyncLoader::FinalizeAudioResource(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			int cnt = pendingResCounts_.value(resId, 0) - 1;
			if (cnt <= 0) pendingResCounts_.remove(resId);
			else pendingResCounts_[resId] = cnt;
		}

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			MarkItemCompleted(taskId);
			return;
		}

		obj_resource* r = ObjType(obj_resource, resId);
		if (r->sound_index > 0)
			audio_free_buffer_sound(r->sound_index);
		r->sound_index = null_;
		r->sound_samples = 0;

		if (!res.ok || !res.audio.ok || !res.audio.pcmData || res.audio.samples <= 0)
		{
			error(/*"errorloadaudio"*/ STR(2891));
			r->ready = false;
			MarkItemCompleted(taskId);
			return;
		}

		Sound* snd = new Sound(res.audio.pcmData, res.audio.samples);
		r->sound_index = snd->id;
		r->sound_samples = snd->samples;
		r->sound_max_sample = ArrType();
		r->sound_min_sample = ArrType();
		const IntType n = (IntType)res.audio.maxSamples.size();
		r->sound_max_sample.vec.Resize(n);
		r->sound_min_sample.vec.Resize(n);
		for (IntType i = 0; i < n; i++)
		{
			r->sound_max_sample.vec[i] = res.audio.maxSamples[(size_t)i];
			r->sound_min_sample.vec[i] = res.audio.minSamples[(size_t)i];
		}
		r->ready = true;
		res_update_display_name(Scope<obj_resource>(r));

		RefreshAfterResourceLoaded(self, resId, e_res_type_SOUND);
		MarkItemCompleted(taskId);
	}

	void AsyncLoader::FinalizeModelResource(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			int cnt = pendingResCounts_.value(resId, 0) - 1;
			if (cnt <= 0) pendingResCounts_.remove(resId);
			else pendingResCounts_[resId] = cnt;
		}

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			MarkItemCompleted(taskId);
			return;
		}

		if (!res.ok)
		{
			if (!res.errorKey.isEmpty())
				error(StringType(res.errorKey));
			ObjType(obj_resource, resId)->ready = false;
			MarkItemCompleted(taskId);
			return;
		}

		// Update bundled filename if ImportMeshFiles ran on the worker thread
		const bool usedBundledSave = res.externalMesh && !res.resolvedFilename.isEmpty() && !res.saveFolder.isEmpty();
		if (usedBundledSave)
			ObjType(obj_resource, resId)->filename = StringType(res.resolvedFilename);

		StringType prevLoad = global::load_folder;
		StringType prevSave = global::save_folder;
		global::load_folder = usedBundledSave ? StringType(res.saveFolder) : StringType(res.loadFolder);
		global::save_folder = StringType(res.saveFolder);

		syncResLoadDepth_++;
		withOne(obj_resource, resId, self->id)
		{
			res_load(ScopeAny(self), res.reload);
			self->ready = true;
		}
		syncResLoadDepth_--;

		global::load_folder = prevLoad;
		global::save_folder = prevSave;

		RefreshAfterResourceLoaded(self, resId, e_res_type_MODEL);
		MarkItemCompleted(taskId);
	}

	void AsyncLoader::FinalizeFontResource(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			int cnt = pendingResCounts_.value(resId, 0) - 1;
			if (cnt <= 0) pendingResCounts_.remove(resId);
			else pendingResCounts_[resId] = cnt;
		}

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			MarkItemCompleted(taskId);
			return;
		}

		StringType prevLoad = global::load_folder;
		StringType prevSave = global::save_folder;
		global::load_folder = StringType(res.loadFolder);
		global::save_folder = StringType(res.saveFolder);

		syncResLoadDepth_++;
		withOne(obj_resource, resId, self->id)
		{
			res_load(ScopeAny(self), res.reload);
			self->ready = true;
		}
		syncResLoadDepth_--;

		global::load_folder = prevLoad;
		global::save_folder = prevSave;

		RefreshAfterResourceLoaded(self, resId, e_res_type_FONT);
		MarkItemCompleted(taskId);
	}

	void AsyncLoader::StartStagedScenery(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource || !res.ok)
		{
			{
				std::lock_guard<std::mutex> lock(mutex_);
				int cnt = pendingResCounts_.value(resId, 0) - 1;
				if (cnt <= 0) pendingResCounts_.remove(resId);
				else pendingResCounts_[resId] = cnt;
			}
			if (!res.ok && !res.errorKey.isEmpty())
				error(StringType(res.errorKey));
			MarkItemCompleted(taskId);
			return;
		}

		auto job = std::make_unique<ActiveStagedJob>();
		job->id = taskId;
		job->generation = res.generation;
		job->resId = resId;
		job->displayName = res.displayName;
		job->loadFolder = res.loadFolder;
		job->saveFolder = res.saveFolder;
		job->sceneryBytes = std::move(res.rawBytes);
		job->isMeshCache = res.usedMeshCache;
		job->progress = 0.2;
		job->statusText = text_get({ /*"loadsceneryopen"*/ STR(2960) }).ToStr().QStr();

		if (!job->isMeshCache)
		{
			ObjType(obj_resource, resId)->load_stage = /*"open"*/ STR(1018);
			if (global::_app && instance_exists(global::_app->popup_loading))
			{
				ObjType(obj_popup, global::_app->popup_loading)->progress = 0.1;
				ObjType(obj_popup, global::_app->popup_loading)->text = text_get({ /*"loadsceneryopen"*/ STR(2960) });
			}
		}

		activeScenery_ = std::move(job);
	}

	void AsyncLoader::StepActiveScenery(ScopeAny self)
	{
		if (!activeScenery_)
			return;

		const IntType resId = activeScenery_->resId;
		const uint64_t taskId = activeScenery_->id;

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			{
				std::lock_guard<std::mutex> lock(mutex_);
				pendingResCounts_.remove(resId);
			}
			activeScenery_.reset();
			MarkItemCompleted(taskId);
			return;
		}

		// Fast path: incremental .meshcache VertexBuffer construction
		if (activeScenery_->isMeshCache)
		{
			obj_resource* r = ObjType(obj_resource, resId);
			QDataStream in(&activeScenery_->sceneryBytes, QIODevice::ReadOnly);
			in.device()->seek(activeScenery_->meshCacheStreamPos);

			if (!activeScenery_->meshCacheHeaderRead)
			{
				uchar format = 0;
				qint64 sizeX = 0, sizeY = 0, sizeZ = 0;
				in >> format >> sizeX >> sizeY >> sizeZ;
				if (in.status() != QDataStream::Ok || format != kBlockMeshCacheFormat || sizeX < 0 || sizeY < 0 || sizeZ < 0)
				{
					// Fallback: cache invalid, reload without cache
					activeScenery_->isMeshCache = false;
					activeScenery_->sceneryBytes.clear();
					{
						std::lock_guard<std::mutex> lock(mutex_);
						int cnt = pendingResCounts_.value(resId, 0) - 1;
						if (cnt <= 0) pendingResCounts_.remove(resId);
						else pendingResCounts_[resId] = cnt;
					}
					QString lf = activeScenery_->loadFolder;
					QString sf = activeScenery_->saveFolder;
					activeScenery_.reset();
					MarkItemCompleted(taskId);
					QueueResourceLoad(resId, true, StringType(lf), StringType(sf));
					return;
				}
				r->scenery_size = { (RealType)sizeX, (RealType)sizeY, (RealType)sizeZ };
				activeScenery_->meshCacheHeaderRead = true;
				activeScenery_->meshCacheDepth = 0;
				activeScenery_->meshCacheVb = 0;
			}

			QElapsedTimer tmr;
			tmr.start();
			int bufsLoaded = 0;
			const int totalBufs = e_block_depth_amount * e_block_vbuffer_amount;

			while (activeScenery_->meshCacheDepth < e_block_depth_amount && (bufsLoaded < 2 || tmr.elapsed() < kMainThreadBudgetMs))
			{
				IntType d = activeScenery_->meshCacheDepth;
				IntType vb = activeScenery_->meshCacheVb;
				vertex_delete_buffer(r->block_vbuffer[d][vb]);
				r->block_vbuffer[d][vb] = (new VertexBuffer(in))->id;
				if (in.status() != QDataStream::Ok)
					break;
				bufsLoaded++;
				activeScenery_->meshCacheVb++;
				if (activeScenery_->meshCacheVb >= e_block_vbuffer_amount)
				{
					activeScenery_->meshCacheVb = 0;
					activeScenery_->meshCacheDepth++;
				}
			}
			activeScenery_->meshCacheStreamPos = in.device()->pos();

			int doneBufs = activeScenery_->meshCacheDepth * e_block_vbuffer_amount + activeScenery_->meshCacheVb;
			activeScenery_->progress = (totalBufs > 0) ? (0.3 + 0.7 * (double)doneBufs / (double)totalBufs) : 1.0;

			{
				std::lock_guard<std::mutex> lock(mutex_);
				for (UIItemInfo& item : trackedItems_)
				{
					if (item.id == taskId)
					{
						item.progress = activeScenery_->progress;
						item.status = text_get({ StringType("asyncloadscenerycache") }).ToStr().QStr();
						break;
					}
				}
			}

			if (activeScenery_->meshCacheDepth >= e_block_depth_amount)
			{
				r->ready = true;
				res_update_display_name(Scope<obj_resource>(r));
				{
					std::lock_guard<std::mutex> lock(mutex_);
					int cnt = pendingResCounts_.value(resId, 0) - 1;
					if (cnt <= 0) pendingResCounts_.remove(resId);
					else pendingResCounts_[resId] = cnt;
				}
				activeScenery_.reset();
				RefreshAfterResourceLoaded(self, resId, e_res_type_SCENERY);
				MarkItemCompleted(taskId);
			}
			return;
		}

		// Standard multi-stage scenery build via res_load_scenery (non-modal!)
		StringType prevLoad = global::load_folder;
		StringType prevSave = global::save_folder;
		global::load_folder = StringType(activeScenery_->loadFolder);
		global::save_folder = StringType(activeScenery_->saveFolder);

		if (!activeScenery_->sceneryBytes.isEmpty() && ObjType(obj_resource, resId)->load_stage == /*"open"*/ STR(1018))
			s_activeSceneryBytes_ = &activeScenery_->sceneryBytes;

		withOne(obj_resource, resId, self->id)
			res_load_scenery(ScopeAny(self));

		s_activeSceneryBytes_ = nullptr;
		if (activeScenery_ && ObjType(obj_resource, resId)->load_stage != /*"open"*/ STR(1018))
			activeScenery_->sceneryBytes.clear();

		global::load_folder = prevLoad;
		global::save_folder = prevSave;

		// Update progress bar info from popup_loading state (if still active)
		if (activeScenery_ && global::_app && instance_exists(global::_app->popup_loading))
		{
			double p = (double)ObjType(obj_popup, global::_app->popup_loading)->progress;
			QString txt = ObjType(obj_popup, global::_app->popup_loading)->text.ToStr().QStr();
			activeScenery_->progress = std::clamp(p, 0.0, 0.99);
			if (!txt.isEmpty())
				activeScenery_->statusText = txt;
			std::lock_guard<std::mutex> lock(mutex_);
			for (UIItemInfo& item : trackedItems_)
			{
				if (item.id == taskId)
				{
					item.progress = activeScenery_->progress;
					if (!txt.isEmpty())
						item.status = txt;
					break;
				}
			}
		}
	}

	void AsyncLoader::StartStagedPack(ScopeAny self, WorkerResult&& res)
	{
		const uint64_t taskId = res.id;
		const IntType resId = res.resId;

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource || !res.ok)
		{
			{
				std::lock_guard<std::mutex> lock(mutex_);
				int cnt = pendingResCounts_.value(resId, 0) - 1;
				if (cnt <= 0) pendingResCounts_.remove(resId);
				else pendingResCounts_[resId] = cnt;
			}
			if (!res.ok && !res.errorKey.isEmpty())
				error(StringType(res.errorKey));
			if (res.resType != e_res_type_PACK_UNZIPPED)
				CleanupTempDir(res.tempExtractDir);
			MarkItemCompleted(taskId);
			return;
		}

		auto job = std::make_unique<ActiveStagedJob>();
		job->id = taskId;
		job->generation = res.generation;
		job->resId = resId;
		job->displayName = res.displayName;
		job->loadFolder = res.loadFolder;
		job->saveFolder = res.saveFolder;
		job->tempExtractDir = res.tempExtractDir;
		job->progress = 0.25;
		job->statusText = text_get({ /*"loadpackmodeltextures"*/ STR(2896) }).ToStr().QStr();

		// Already unzipped off-thread! Jump straight to modeltextures stage.
		withOne(obj_resource, resId, self->id)
		{
			self->type = e_res_type_PACK;
			self->load_stage = /*"modeltextures"*/ STR(1485);
			global::load_assets_dir = StringType(job->tempExtractDir);
			res_load_pack_version(ScopeAny(self));
		}

		if (global::_app && instance_exists(global::_app->popup_loading))
		{
			ObjType(obj_popup, global::_app->popup_loading)->progress = 0.25;
			ObjType(obj_popup, global::_app->popup_loading)->text = text_get({ /*"loadpackmodeltextures"*/ STR(2896) });
		}

		activePack_ = std::move(job);
	}

	void AsyncLoader::StepActivePack(ScopeAny self)
	{
		if (!activePack_)
			return;

		const IntType resId = activePack_->resId;
		const uint64_t taskId = activePack_->id;

		if (!instance_exists(resId) || Obj(resId)->subAssetId != ID_obj_resource)
		{
			{
				std::lock_guard<std::mutex> lock(mutex_);
				pendingResCounts_.remove(resId);
			}
			CleanupTempDir(activePack_->tempExtractDir);
			activePack_.reset();
			MarkItemCompleted(taskId);
			return;
		}

		StringType prevLoad = global::load_folder;
		StringType prevSave = global::save_folder;
		global::load_folder = StringType(activePack_->loadFolder);
		global::save_folder = StringType(activePack_->saveFolder);
		global::load_assets_dir = StringType(activePack_->tempExtractDir);

		withOne(obj_resource, resId, self->id)
			res_load_pack(ScopeAny(self));

		global::load_folder = prevLoad;
		global::save_folder = prevSave;

		if (activePack_ && global::_app && instance_exists(global::_app->popup_loading))
		{
			double p = (double)ObjType(obj_popup, global::_app->popup_loading)->progress;
			QString txt = ObjType(obj_popup, global::_app->popup_loading)->text.ToStr().QStr();
			activePack_->progress = std::clamp(p, 0.0, 0.99);
			if (!txt.isEmpty())
				activePack_->statusText = txt;
			std::lock_guard<std::mutex> lock(mutex_);
			for (UIItemInfo& item : trackedItems_)
			{
				if (item.id == taskId)
				{
					item.progress = activePack_->progress;
					if (!txt.isEmpty())
						item.status = txt;
					break;
				}
			}
		}
	}

	bool AsyncLoader::OnLegacyStageFinished(ScopeAny self)
	{
		if (activeScenery_)
		{
			const IntType resId = activeScenery_->resId;
			const uint64_t taskId = activeScenery_->id;
			const QString tempDir = activeScenery_->tempExtractDir;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				int cnt = pendingResCounts_.value(resId, 0) - 1;
				if (cnt <= 0) pendingResCounts_.remove(resId);
				else pendingResCounts_[resId] = cnt;
			}
			activeScenery_.reset();
			CleanupTempDir(tempDir);
			if (instance_exists(resId) && Obj(resId)->subAssetId == ID_obj_resource)
			{
				res_update_display_name(Scope<obj_resource>(ObjType(obj_resource, resId)));
				RefreshAfterResourceLoaded(self, resId, e_res_type_SCENERY);
			}
			MarkItemCompleted(taskId);
			return true;
		}

		if (activePack_)
		{
			const IntType resId = activePack_->resId;
			const uint64_t taskId = activePack_->id;
			const QString tempDir = activePack_->tempExtractDir;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				int cnt = pendingResCounts_.value(resId, 0) - 1;
				if (cnt <= 0) pendingResCounts_.remove(resId);
				else pendingResCounts_[resId] = cnt;
			}
			activePack_.reset();
			if (tempDir != StringType(unzip_directory).QStr())
				CleanupTempDir(tempDir);
			if (instance_exists(resId) && Obj(resId)->subAssetId == ID_obj_resource)
			{
				res_update_display_name(Scope<obj_resource>(ObjType(obj_resource, resId)));
				RefreshAfterResourceLoaded(self, resId, e_res_type_PACK);
			}
			MarkItemCompleted(taskId);
			return true;
		}

		return false;
	}

	// =========================================================================
	// Non-Blocking Progress Bar UI (Bottom Shortcut Bar + Floating Fallback + Drawer)
	// =========================================================================

	void AsyncLoader::DrawShortcutBarSection(ScopeAny self, RealType barX, RealType barY, RealType barW, RealType barH)
	{
		drewInShortcutBarThisFrame_ = false;
		mouseOverUI_ = false;

		if (!ShouldDrawUI())
			return;

		const RealType pillW = std::min((RealType)340.0, std::max((RealType)220.0, barW * 0.35));
		const RealType pillH = barH;
		const RealType pillX = barX + barW - pillW;
		const RealType pillY = barY;

		lastAnchorRightX_ = pillX + pillW - 8.0;
		lastAnchorBottomY_ = pillY - 6.0;
		drewInShortcutBarThisFrame_ = true;

		DrawProgressPill(self, pillX, pillY, pillW, pillH, true);
	}

	void AsyncLoader::DrawOverlay(ScopeAny self)
	{
		if (!ShouldDrawUI())
		{
			mouseOverUI_ = false;
			drawerOpen_ = false;
			drewInShortcutBarThisFrame_ = false;
			return;
		}

		// Floating bottom-right fallback when shortcut bar is hidden or not drawn
		if (!drewInShortcutBarThisFrame_)
		{
			mouseOverUI_ = false;
			const RealType winW = global::_app->window_width;
			const RealType winH = global::_app->window_height;
			const RealType pillW = std::min((RealType)340.0, std::max((RealType)240.0, winW - 32.0));
			const RealType pillH = 34.0;
			const RealType pillX = winW - pillW - 14.0;
			const RealType pillY = winH - pillH - 14.0;

			lastAnchorRightX_ = pillX + pillW;
			lastAnchorBottomY_ = pillY - 8.0;

			DrawProgressPill(self, pillX, pillY, pillW, pillH, false);
		}

		if (drawerOpen_ && IsBusy())
			DrawExpandedDrawer(self, lastAnchorRightX_, lastAnchorBottomY_);

		if (mouseOverUI_ && global::_app)
			global::_app->toast_mouseon = true;

		drewInShortcutBarThisFrame_ = false;
	}

	void AsyncLoader::DrawProgressPill(ScopeAny self, RealType x, RealType y, RealType w, RealType h, bool docked)
	{
		const bool busy = IsBusy();
		RealType alpha = 1.0;
		if (!busy && doneFadeTimer_ > 0.0)
			alpha = std::clamp(doneFadeTimer_ / 0.5, 0.0, 1.0);

		const bool hoverAll = app_mouse_box(self, x, y, w, h);
		if (hoverAll)
			mouseOverUI_ = true;

		draw_set_alpha(alpha);

		if (docked)
		{
			// Subtle vertical divider & hover tint inside shortcut bar
			draw_box(x, y + 1.0, w, h - 1.0, false, global::c_level_top, 1.0);
			if (hoverAll)
				draw_box(x, y + 1.0, w, h - 1.0, false, global::c_overlay, global::a_overlay * 0.6);
			draw_divide_vertical(x, y + 4.0, h - 8.0);
		}
		else
		{
			draw_dropshadow(self, x, y, w, h, c_black, alpha);
			draw_box(x, y, w, h, false, global::c_level_top, 1.0);
			if (hoverAll)
				draw_box(x, y, w, h, false, global::c_overlay, global::a_overlay * 0.5);
			draw_outline(x, y, w, h, 1.0, busy ? global::c_accent : global::c_border, busy ? 0.85 : global::a_border, true);
		}

		// Gather compact label & progress
		QString labelText;
		int pct = 100;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (busy)
			{
				QString activeName;
				for (const UIItemInfo& it : trackedItems_)
				{
					if (it.active)
					{
						activeName = it.name;
						break;
					}
				}
				if (activeName.isEmpty() && !trackedItems_.isEmpty())
					activeName = trackedItems_.first().name;

				int shownDone = std::min(completedCount_ + 1, std::max(1, totalCount_));
				if (totalCount_ > 1)
					labelText = QString("%1 (%2/%3)").arg(activeName).arg(shownDone).arg(totalCount_);
				else
					labelText = activeName.isEmpty() ? text_get({ StringType("asyncloading") }).ToStr().QStr() : activeName;
				pct = std::clamp((int)std::floor(smoothedProgress_ * 100.0 + 0.5), 0, 99);
			}
			else
			{
				labelText = text_get({ StringType("asyncloaddone") }).ToStr().QStr();
				pct = 100;
			}
		}

		const RealType cy = y + h * 0.5;
		const RealType pad = 8.0;
		const RealType btnSize = 20.0;

		// Right-side buttons (Cancel + Expand chevron) when busy
		RealType rightEdge = x + w - pad;
		bool clickedCancel = false;
		bool cancelHover = false;
		if (busy)
		{
			const RealType cancelX = rightEdge - btnSize;
			const RealType cancelY = cy - btnSize * 0.5;
			cancelHover = app_mouse_box(self, cancelX, cancelY, btnSize, btnSize);
			if (cancelHover)
			{
				draw_box(cancelX, cancelY, btnSize, btnSize, false, global::c_error, 0.22);
				tip_set(self, text_get({ StringType("asyncloadcanceltooltip") }), cancelX, cancelY, btnSize, btnSize);
				global::_app->mouse_cursor = cr_handpoint;
				if (global::_app->mouse_left_pressed && global::_app->window_busy == /*""*/ STR(0))
					cancelBtnPressed_ = true;
				if (cancelBtnPressed_ && global::_app->mouse_left_released)
					clickedCancel = true;
			}
			draw_image({ ID_spr_icons, icons_CLOSE_SMALL, cancelX + btnSize * 0.5, cancelY + btnSize * 0.5, 1.0, 1.0, cancelHover ? global::c_error : global::c_text_secondary, cancelHover ? 1.0 : global::a_text_secondary });
			rightEdge = cancelX - 4.0;

			const RealType chevX = rightEdge - btnSize;
			const RealType chevY = cy - btnSize * 0.5;
			const bool chevHover = app_mouse_box(self, chevX, chevY, btnSize, btnSize);
			if (chevHover)
			{
				draw_box(chevX, chevY, btnSize, btnSize, false, global::c_overlay, global::a_overlay);
				tip_set(self, text_get({ StringType("asyncloaddetailstooltip") }), chevX, chevY, btnSize, btnSize);
				global::_app->mouse_cursor = cr_handpoint;
			}
			draw_image({ ID_spr_icons, drawerOpen_ ? icons_CHEVRON_DOWN_TINY : icons_CHEVRON_UP_TINY, chevX + btnSize * 0.5, chevY + btnSize * 0.5, 1.0, 1.0, global::c_text_secondary, global::a_text_secondary });
			rightEdge = chevX - 6.0;
		}
		else
		{
			cancelBtnPressed_ = false;
			pillPressed_ = false;
		}

		// Percentage label + progress bar
		draw_set_font(global::_app->font_caption);
		const StringType pctStr = StringType(QString::number(pct) + "%");
		const RealType pctW = 30.0;
		const RealType barW = 78.0;
		const RealType barH = 5.0;
		const RealType pctX = rightEdge;
		const RealType progBarX = pctX - pctW - barW - 4.0;
		const RealType progBarY = cy - barH * 0.5;

		draw_label(self, { pctStr, pctX, cy, fa_right, fa_middle, global::c_text_secondary, global::a_text_secondary, global::_app->font_caption });
		draw_box(progBarX, progBarY, barW, barH, false, global::c_border, global::a_border);
		const RealType fillRatio = busy ? std::clamp(smoothedProgress_, 0.03, 1.0) : 1.0;
		draw_box(progBarX, progBarY, barW * fillRatio, barH, false, global::c_accent, 1.0);

		// Animated status indicator dot/icon + clipped filename on left
		const RealType iconX = x + pad + 6.0;
		if (busy)
		{
			const RealType pulse = 0.55 + 0.45 * std::sin(spinnerAngle_ * 0.08);
			draw_box(iconX - 3.0, cy - 3.0, 6.0, 6.0, false, global::c_accent, pulse);
		}
		else
		{
			draw_box(iconX - 3.0, cy - 3.0, 6.0, 6.0, false, global::c_accent, 1.0);
		}

		const RealType textX = iconX + 10.0;
		const RealType maxTextW = std::max((RealType)40.0, progBarX - textX - 8.0);
		draw_set_font(global::_app->font_caption);
		draw_label(self, { string_limit(StringType(labelText), maxTextW), textX, cy, fa_left, fa_middle, global::c_text_main, global::a_text_main, global::_app->font_caption });

		// Click pill (excluding Cancel button) toggles the details drawer — only when press started on the control
		if (clickedCancel)
		{
			cancelBtnPressed_ = false;
			pillPressed_ = false;
			CancelAll(self, true);
		}
		else if (busy && hoverAll && !cancelHover)
		{
			global::_app->mouse_cursor = cr_handpoint;
			if (global::_app->mouse_left_pressed && global::_app->window_busy == /*""*/ STR(0))
				pillPressed_ = true;
			if (pillPressed_ && global::_app->mouse_left_released)
				drawerOpen_ = !drawerOpen_;
		}
		if (!global::_app->mouse_left)
		{
			cancelBtnPressed_ = false;
			pillPressed_ = false;
		}

		draw_set_alpha(1.0);
	}

	void AsyncLoader::DrawExpandedDrawer(ScopeAny self, RealType anchorRightX, RealType anchorBottomY)
	{
		QVector<UIItemInfo> itemsCopy;
		int total = 0;
		int completed = 0;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			itemsCopy = trackedItems_;
			total = totalCount_;
			completed = completedCount_;
		}

		const int maxRows = 7;
		const int shownRows = std::min((int)itemsCopy.size(), maxRows);
		const int extraRows = std::max(0, (int)itemsCopy.size() - maxRows);
		const RealType rowH = 26.0;
		const RealType headerH = 34.0;
		const RealType overallBarH = 28.0;
		const RealType extraH = (extraRows > 0) ? 20.0 : 0.0;
		const RealType pad = 12.0;

		const RealType w = 348.0;
		const RealType h = pad + headerH + overallBarH + (shownRows * rowH) + extraH + pad;
		const RealType x = std::max((RealType)12.0, anchorRightX - w);
		const RealType y = std::max((RealType)36.0, anchorBottomY - h);

		const bool hoverDrawer = app_mouse_box(self, x, y, w, h);
		if (hoverDrawer)
			mouseOverUI_ = true;

		// Close drawer if user clicks outside both drawer and pill
		if (!hoverDrawer && !mouseOverUI_ && (global::_app->mouse_left_pressed || global::_app->mouse_right_pressed))
		{
			drawerOpen_ = false;
			return;
		}

		draw_dropshadow(self, x, y, w, h, c_black, 1.0);
		draw_box(x, y, w, h, false, global::c_level_top, 1.0);
		draw_outline(x, y, w, h, 1.0, global::c_border, global::a_border, true);

		RealType curY = y + pad;
		const RealType innerX = x + pad;
		const RealType innerW = w - pad * 2.0;

		// Header row: title + count + Cancel button
		draw_set_font(global::_app->font_subheading);
		const StringType title = text_get({ StringType("asyncloadtitle") });
		draw_label(self, { title, innerX, curY + 10.0, fa_left, fa_middle, global::c_text_main, global::a_text_main, global::_app->font_subheading });

		const StringType countStr = StringType(QString("%1 / %2").arg(completed).arg(std::max(1, total)));
		const RealType cancelBtnW = 68.0;
		const RealType cancelBtnH = 22.0;
		const RealType cancelBtnX = innerX + innerW - cancelBtnW;
		const RealType cancelBtnY = curY;

		draw_label(self, { countStr, cancelBtnX - 10.0, curY + 11.0, fa_right, fa_middle, global::c_text_secondary, global::a_text_secondary, global::_app->font_caption });

		const bool cancelHover = app_mouse_box(self, cancelBtnX, cancelBtnY, cancelBtnW, cancelBtnH);
		draw_box(cancelBtnX, cancelBtnY, cancelBtnW, cancelBtnH, false, cancelHover ? global::c_error : global::c_level_middle, cancelHover ? 0.25 : 1.0);
		draw_outline(cancelBtnX, cancelBtnY, cancelBtnW, cancelBtnH, 1.0, cancelHover ? global::c_error : global::c_border, cancelHover ? 0.9 : global::a_border, true);
		draw_label(self, { text_get({ StringType("asyncloadcancel") }), cancelBtnX + cancelBtnW * 0.5, cancelBtnY + cancelBtnH * 0.5, fa_center, fa_middle, cancelHover ? global::c_error : global::c_text_main, 1.0, global::_app->font_caption });
		if (cancelHover)
		{
			global::_app->mouse_cursor = cr_handpoint;
			if (global::_app->mouse_left_pressed && global::_app->window_busy == /*""*/ STR(0))
				drawerCancelBtnPressed_ = true;
			if (drawerCancelBtnPressed_ && global::_app->mouse_left_released)
			{
				drawerCancelBtnPressed_ = false;
				CancelAll(self, true);
				return;
			}
		}
		if (!global::_app->mouse_left)
			drawerCancelBtnPressed_ = false;

		curY += headerH;

		// Overall progress bar
		const int overallPct = std::clamp((int)std::floor(smoothedProgress_ * 100.0 + 0.5), 0, 99);
		draw_label(self, { text_get({ StringType("asyncloadoverall") }), innerX, curY + 4.0, fa_left, fa_middle, global::c_text_secondary, global::a_text_secondary, global::_app->font_caption });
		draw_label(self, { StringType(QString::number(overallPct) + "%"), innerX + innerW, curY + 4.0, fa_right, fa_middle, global::c_text_main, global::a_text_main, global::_app->font_caption });
		draw_box(innerX, curY + 14.0, innerW, 6.0, false, global::c_border, global::a_border);
		draw_box(innerX, curY + 14.0, innerW * std::clamp(smoothedProgress_, 0.02, 1.0), 6.0, false, global::c_accent, 1.0);
		curY += overallBarH;

		draw_divide(innerX, curY - 4.0, innerW);

		// Active & queued items
		for (int i = 0; i < shownRows; i++)
		{
			const UIItemInfo& item = itemsCopy[i];
			const RealType ry = curY + i * rowH;

			if (item.active)
				draw_box(innerX, ry + 7.0, 5.0, 5.0, false, global::c_accent, 1.0);
			else
				draw_box(innerX, ry + 7.0, 5.0, 5.0, false, global::c_text_tertiary, global::a_text_tertiary);

			draw_set_font(global::_app->font_caption);
			const RealType statusMaxW = 120.0;
			const RealType nameMaxW = innerW - statusMaxW - 18.0;
			draw_label(self, { string_limit(StringType(item.name), nameMaxW), innerX + 12.0, ry + 9.0, fa_left, fa_middle, item.active ? global::c_text_main : global::c_text_secondary, item.active ? global::a_text_main : global::a_text_secondary, global::_app->font_caption });
			draw_label(self, { string_limit(StringType(item.status), statusMaxW), innerX + innerW, ry + 9.0, fa_right, fa_middle, item.active ? global::c_accent : global::c_text_tertiary, item.active ? 1.0 : global::a_text_tertiary, global::_app->font_caption });

			// Mini per-item bar
			draw_box(innerX + 12.0, ry + 19.0, innerW - 12.0, 2.0, false, global::c_border, global::a_border * 0.7);
			if (item.active)
				draw_box(innerX + 12.0, ry + 19.0, (innerW - 12.0) * std::clamp(item.progress, 0.05, 1.0), 2.0, false, global::c_accent, 0.9);
		}

		if (extraRows > 0)
		{
			const RealType ey = curY + shownRows * rowH + 6.0;
			draw_label(self, { text_get({ StringType("asyncloadmore"), extraRows }), innerX + 12.0, ey, fa_left, fa_middle, global::c_text_tertiary, global::a_text_tertiary, global::_app->font_caption });
		}
	}
}
