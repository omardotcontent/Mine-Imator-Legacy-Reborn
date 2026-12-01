#pragma once

#include "Common.hpp"
#include "Type/VarType.hpp"
#include "Type/ArrType.hpp"
#include "Asset/Scope.hpp"

#include <QString>
#include <QVector>
#include <QHash>

namespace CppProject
{
	struct obj_timeline;

	enum AnimLayerBlendMode : IntType
	{
		e_anim_layer_ADDITIVE = 0,
		e_anim_layer_OVERRIDE = 1
	};

	struct AnimLayer
	{
		IntType id = 0; // 0 = Base layer (cannot be deleted or reordered)
		StringType name = StringType("Base");
		IntType blendMode = e_anim_layer_OVERRIDE;
		RealType weight = 1.0; // 0.0 .. 1.0
		BoolType muted = false;
		BoolType solo = false;
		BoolType locked = false;
	};

	// Lifecycle & Timeline hooks
	void anim_layers_reset();
	void anim_layers_on_timeline_destroy(IntType tlId);
	BoolType anim_layers_is_active_locked();
	BoolType anim_layers_has_active_stack();
	void anim_layers_fill_new_keyframe(Scope<obj_timeline> tl, IntType kfId, RealType pos);
	VarType anim_layers_convert_keyframe_write(IntType tlId, RealType kfPos, VarType vid, VarType targetFinalVal);
	VarType anim_layers_clamp_keyframe_write(VarType vid, VarType nval);
	void anim_layers_evaluate_timeline(Scope<obj_timeline> tl);
	void anim_layers_extend_length(VarType& len);

	// Layer operations
	IntType anim_layers_count();
	IntType anim_layers_get_active_index();
	void anim_layers_set_active(ScopeAny self, IntType index);
	IntType anim_layers_add(ScopeAny self, IntType blendMode);
	void anim_layers_delete(ScopeAny self, IntType index);
	void anim_layers_duplicate(ScopeAny self, IntType index);
	void anim_layers_move(ScopeAny self, IntType index, IntType delta);
	void anim_layers_merge_down(ScopeAny self, IntType index);

	// Project JSON serialization hooks
	void anim_layers_prepare_save();
	void anim_layers_finish_save();
	void anim_layers_save_project_json();
	void anim_layers_load_project_json(VarType timelineMap);
	void anim_layers_save_tl_json(IntType tlId);
	void anim_layers_load_tl_json(IntType tlId, VarType tlMap);
	void anim_layers_finish_load(ScopeAny self);

	// Timeline UI hooks
	RealType anim_layers_get_panel_width(RealType contentWidth);
	RealType anim_layers_draw_header_controls(ScopeAny self, RealType x, RealType y, RealType h, RealType maxW);
	void anim_layers_draw_panel(ScopeAny self, RealType x, RealType y, RealType w, RealType h);
	void anim_layers_menu_draw(ScopeAny self);
	void action_anim_layer_rename(ScopeAny self, VarType text);

	// Undo/Redo & Popup resize hooks
	void action_anim_layers_history(ScopeAny self);
	void anim_layers_on_history_create(IntType histId);
	void anim_layers_on_history_destroy(IntType histId);
	void anim_layers_sync_for_history(IntType histId, BoolType isUndo);
	BoolType anim_layers_menu_block_close();
}
