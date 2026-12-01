#pragma once

#include "Common.hpp"
#include "Type/VarType.hpp"
#include "Type/VecType.hpp"
#include "Type/MatrixType.hpp"
#include "Render/Matrix.hpp"
#include "Asset/Scope.hpp"

#include <QString>
#include <QVector>
#include <QHash>
#include <QMap>
#include <memory>
#include <cstdint>

namespace CppProject
{
	struct ExtRigBone
	{
		QString name;
		IntType parentIndex = -1;
		IntType gltfNodeIndex = -1;
		Matrix restLocal = Matrix::Identity();
		Matrix restWorld = Matrix::Identity();
		Matrix invRestWorld = Matrix::Identity();
		Matrix origFromUnit = Matrix::Identity();
		Matrix restLocalOrig = Matrix::Identity();
		Matrix parentGapOrig = Matrix::Identity();
		VecType localTip = VecType(0.0, 0.0, 6.0);
		RealType visualLength = 6.0;
		BoolType isSkinnedJoint = false;
		// Rigid submeshes owned directly by this bone in bone-local space (material key -> VertexBuffer id)
		QMap<QString, IntType> rigidVbufMap;
	};

	struct ExtRigMorphDelta
	{
		uint32_t vertIdx = 0;
		float dx = 0.0f, dy = 0.0f, dz = 0.0f;
		float dnx = 0.0f, dny = 0.0f, dnz = 0.0f;
	};

	struct ExtRigMorphTarget
	{
		QString name;
		RealType defaultWeight = 0.0;
		// Indexed by ExternalRigModel::skinnedSubmeshes index
		QVector<QVector<ExtRigMorphDelta>> submeshDeltas;
	};

	struct ExtRigSkinnedVert
	{
		float px = 0.0f, py = 0.0f, pz = 0.0f;
		float nx = 0.0f, ny = 0.0f, nz = 1.0f;
		float tx = 1.0f, ty = 0.0f, tz = 0.0f;
		float u = 0.0f, v = 0.0f;
		float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
		uint16_t joints[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
		float weights[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
	};

	struct ExtRigSkinnedSubmesh
	{
		QString matKey;
		IntType skinIndex = -1; // -1 when morph-only on rigidOwnerBone
		IntType rigidOwnerBone = -1;
		QVector<ExtRigSkinnedVert> restVerts;
		QVector<uint32_t> indices;
	};

	struct ExtRigSkin
	{
		QVector<IntType> jointBoneIndices;
		QVector<Matrix> inverseBindMatrices;
	};

	struct ExtRigAnimTrack
	{
		enum Kind
		{
			Translation = 0,
			Rotation = 1,
			Scale = 2,
			Weights = 3
		};
		IntType boneIndex = -1; // -1 for morph target weights on root/mesh node
		Kind kind = Rotation;
		BoolType rotationIsEulerDeg = false; // true for Blockbench Euler deg, false for glTF xyzw quaternion
		IntType interp = 0; // 0 = LINEAR, 1 = STEP, 2 = CUBICSPLINE
		QVector<RealType> times; // seconds
		QVector<QVector<RealType>> values;
	};

	struct ExtRigAnimation
	{
		QString name;
		RealType duration = 0.0;
		BoolType loop = false;
		QVector<ExtRigAnimTrack> tracks;
	};

	struct ExternalRigModel
	{
		IntType modelMapId = 0;
		QString format; // "gltf", "bbmodel", "obj"
		QString modelFormat; // Blockbench meta.model_format ("java_block", "bedrock", "free", etc.)
		QVector<ExtRigBone> bones;
		QHash<QString, IntType> boneNameToIndex;
		QVector<ExtRigSkin> skins;
		QVector<ExtRigSkinnedSubmesh> skinnedSubmeshes;
		QVector<ExtRigMorphTarget> morphTargets;
		QVector<ExtRigAnimation> animations;
		RealType modelRadius = 16.0;
	};

	// Global viewport overlay & picking settings for external model rigs
	extern IntType g_ext_rig_bone_style;   // 0 = Octahedron, 1 = Stick, 2 = Spheres
	extern RealType g_ext_rig_bone_size;   // 0.25 .. 3.0 (default 1.0)
	extern BoolType g_ext_rig_xray_pick;   // click bones directly through mesh
	extern BoolType g_ext_rig_always_show; // draw skeleton even when rig isn't selected
	extern IntType g_ext_rig_hovered_tl;   // currently hovered bone timeline ID
	extern QHash<IntType, IntType> g_ext_rig_selected_anim; // rootTlId -> selected animation clip index
	extern QHash<IntType, IntType> g_ext_rig_import_loops;  // rootTlId -> repeat count on import (default 1)

	// Matrix conversion & decomposition utilities (Mine-imator Y->Z swap & column/row order)
	Matrix ExtRigConvertYupMatToMineImator(const double gltfColMajor[16], double scale);
	Matrix ExtRigBuildGltfTRSMat(double tx, double ty, double tz, double qx, double qy, double qz, double qw, double sx, double sy, double sz);
	Matrix ExtRigBuildBlockbenchLocalMat(const VecType& deltaOriginMi, const VecType& rotDegYup);
	VecType ExtRigMatrixToMineImatorEuler(const Matrix& rotMat);
	void ExtRigDecomposeToMineImatorTRS(const Matrix& mat, VecType& outPos, VecType& outRotDeg, VecType& outSca);
	QString ExtRigMakeUniqueBoneName(QHash<QString, IntType>& nameCounts, const QString& rawName, const QString& fallbackPrefix, IntType fallbackIdx);

	// Lifecycle & registration
	void ext_rig_register(IntType modelMapId, std::shared_ptr<ExternalRigModel> rig);
	void ext_rig_free_model(IntType modelMapId);
	void ext_rig_free_timeline(IntType tlId);
	void ext_rig_clear_all();

	// Queries
	std::shared_ptr<ExternalRigModel> ext_rig_get_model_by_map(IntType modelMapId);
	std::shared_ptr<ExternalRigModel> ext_rig_get_model_for_temp(VarType tempId);
	std::shared_ptr<ExternalRigModel> ext_rig_get_model_for_tl(IntType tlId);
	BoolType ext_rig_temp_has_rig(VarType tempId);
	BoolType ext_rig_tl_has_rig(IntType tlId);
	IntType ext_rig_get_root_tl(IntType tlId);
	BoolType ext_rig_is_bone_tl(IntType tlId);
	BoolType ext_rig_temp_has_bone_name(VarType tempId, const QString& boneName);
	BoolType ext_rig_get_bone_rest_matrix(IntType tlId, MatrixType& outRestMat);
	void ext_rig_get_morph_weights_for_tl(IntType rootTlId, QVector<RealType>& outWeights);

	// Custom model Inverse Kinematics (2-bone analytic + N-bone FABRIK)
	BoolType ext_rig_supports_ik(IntType tlId);
	void ext_rig_solve_bone_ik(ScopeAny self, IntType effectorTl);
	BoolType ext_rig_solve_custom_bend_ik(ScopeAny self, IntType parentTl, IntType bendTl);
	BoolType ext_rig_get_bone_ik_delta(IntType boneTlId, MatrixType& outDeltaMat);
	void ext_rig_clear_bone_ik(IntType boneTlId);

	// Timeline part spawning & project load sync
	void ext_rig_spawn_timeline_parts(ScopeAny self, IntType rootTlId, BoolType collapseRoot = true);
	void ext_rig_sync_timeline_parts(ScopeAny self, IntType rootTlId);

	// Rendering hooks (implemented with ExtMesh render helper in Scripts78.cpp)
	BoolType ext_rig_render_root_tl(IntType rootTlId, IntType modelMapId, VarType res);
	BoolType ext_rig_render_bone_tl(IntType boneTlId);

	// Viewport X-Ray bone overlays & click-through picking
	void ext_rig_draw_overlays(ScopeAny self, IntType view, IntType tlId);
	IntType ext_rig_pick_bone(ScopeAny self, RealType mouseLocalX, RealType mouseLocalY);

	// Pose & animation QoL actions
	void ext_rig_action_reset_bone(ScopeAny self);
	void ext_rig_action_reset_pose(ScopeAny self);
	void ext_rig_action_mirror_pose(ScopeAny self);
	void ext_rig_action_expand_bones(ScopeAny self, BoolType expand);
	void ext_rig_action_import_animation(ScopeAny self, IntType animIndex);
	void ext_rig_action_import_animation_for_tl(ScopeAny self, IntType rootTlId, IntType animIndex, IntType repeatCount = 1, BoolType clearExisting = false, BoolType pushHistory = true);
	void ext_rig_action_reset_morphs(ScopeAny self);
	void ext_rig_action_history(ScopeAny self);

	// Callback implemented in Scripts78.cpp to render one submesh with full material override & PBR support
	// passFilter: -1 = all, 0 = opaque/mask only, 1 = translucent only
	extern BoolType ext_mesh_render_vbuf_with_meta(IntType vbufId, IntType modelMapId, const QString& matKey, VarType res, IntType activeTlId, int passFilter = -1);
	// Callbacks in Scripts78.cpp for morph target weights stored in TlExtData
	extern void tl_ext_get_morph_weights(IntType rootTlId, const QStringList& names, const QVector<RealType>& defaults, QVector<RealType>& outWeights);
	extern void tl_ext_set_morph_weight_at_kf(ScopeAny self, IntType rootTlId, IntType kfId, const QString& name, RealType val, bool isUndo, bool eraseKey);
}
