#include "AnimLayers.hpp"
#include "Generated/Scripts.hpp"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace CppProject
{
	extern void tl_ext_copy_keyframe(IntType fromKf, IntType toKf);
	extern std::shared_ptr<void> tl_ext_clone_kf_shared(IntType kfId);
	extern void tl_ext_restore_kf_shared(IntType kfId, const std::shared_ptr<void>& ptr);
	extern void tl_ext_evaluate_layer_stack(IntType tlId, const QVector<IntType>& kfLists, const QVector<IntType>& blendModes, const QVector<RealType>& weights, RealType markerPos);
	extern std::shared_ptr<void> tl_ext_eval_merge_down(IntType tlId, IntType lowListId, IntType upListId, RealType pos, IntType upperBlendMode, RealType upperWeight);

	static constexpr IntType kScriptIdAnimLayerMenuDraw = IntType(3056);
	static constexpr IntType kScriptIdAnimLayerRename = IntType(3057);
	static constexpr IntType kScriptIdAnimLayerHistory = IntType(3065);

	struct SavedLayerKeyframe
	{
		RealType position = 0.0;
		QVector<VarType> values;
		BoolType selected = false;
		std::shared_ptr<void> extData;
	};

	struct AnimLayersSnapshot
	{
		QVector<AnimLayer> layers;
		IntType activeIndex = 0;
		IntType nextId = 1;
		// timeline save_id -> (layerId -> keyframes)
		QHash<QString, QHash<IntType, QVector<SavedLayerKeyframe>>> tlKeyframes;
	};

	struct AnimLayerHistoryPair
	{
		AnimLayersSnapshot beforeSnap;
		AnimLayersSnapshot afterSnap;
	};

	struct AnimLayersState
	{
		QVector<AnimLayer> layers;
		IntType activeIndex = 0;
		IntType nextId = 1;
		BoolType panelExpanded = false;
		RealType panelScrollY = 0.0;
		RealType panelWidth = 220.0;
		BoolType panelResizing = false;
		RealType panelResizeOffsetX = 0.0;

		IntType renamingLayerId = -1;
		IntType renameTbx = 0;
		StringType renameOldName;

		IntType lastClickedLayerId = -1;
		double lastClickTimeMs = 0.0;

		// Resizable dropdown menu window state
		RealType menuWidth = 224.0;
		RealType menuHeightOverride = 0.0;
		RealType menuScrollY = 0.0;
		IntType menuResizeMask = 0;
		BoolType menuJustFinishedResize = false;
		RealType menuDragStartMX = 0.0;
		RealType menuDragStartMY = 0.0;
		RealType menuDragStartW = 224.0;
		RealType menuDragStartH = 140.0;
		RealType menuDragStartX = 0.0;
		RealType menuDragStartY = 0.0;

		// For non-active layers: tlId -> (layerId -> ds_list_id of obj_keyframe IDs)
		QHash<IntType, QHash<IntType, IntType>> tlLists;

		// Undo/Redo history snapshots keyed by obj_history id
		QHash<IntType, AnimLayerHistoryPair> historySnapshots;
		QHash<IntType, IntType> histActiveLayerId;
		IntType historySuppressDepth = 0;
		BoolType inHistoryReplay = false;

		// Save/Load temporary state
		IntType savedActiveBeforeSave = 0;
		IntType pendingLoadActive = 0;

		AnimLayersState()
		{
			ResetToBase();
		}

		void ResetToBase()
		{
			layers.clear();
			AnimLayer base;
			base.id = 0;
			base.name = StringType("Base");
			base.blendMode = e_anim_layer_OVERRIDE;
			base.weight = 1.0;
			base.muted = false;
			base.solo = false;
			base.locked = false;
			layers.append(base);
			activeIndex = 0;
			nextId = 1;
			renamingLayerId = -1;
			lastClickedLayerId = -1;
			pendingLoadActive = 0;
		}
	};

	static AnimLayersState& GetState()
	{
		static AnimLayersState s;
		return s;
	}

	static BoolType IsChannelMeta(IntType vid)
	{
		return (vid == e_value_TRANSITION ||
			vid == e_value_EASE_IN_X ||
			vid == e_value_EASE_IN_Y ||
			vid == e_value_EASE_OUT_X ||
			vid == e_value_EASE_OUT_Y);
	}

	static BoolType IsChannelColor(IntType vid)
	{
		return tl_value_is_color(vid) || (vid == e_value_BG_FOG_OBJECT_COLOR);
	}

	static BoolType IsChannelDiscrete(IntType vid)
	{
		if (tl_value_is_bool(vid) || tl_value_is_string(vid) || tl_value_is_obj(vid) || tl_value_is_texture(vid))
			return true;
		switch ((IntType)vid)
		{
			case e_value_CUSTOM_ITEM_SLOT:
			case e_value_ITEM_SLOT:
			case e_value_CAM_LIGHT_MANAGEMENT:
			case e_value_CAM_TONEMAPPER:
			case e_value_CAM_SHAKE_MODE:
			case e_value_BG_GROUND_SLOT:
			case e_value_BG_SKY_MOON_PHASE:
			case e_value_CAM_BLADE_AMOUNT:
			case e_value_CAM_WIDTH:
			case e_value_CAM_HEIGHT:
			case e_value_SEED:
				return true;
			default:
				return false;
		}
	}

	static BoolType IsChannelMultiplicative(IntType vid)
	{
		return (vid == e_value_SCA_X || vid == e_value_SCA_Y || vid == e_value_SCA_Z || vid == e_value_PATH_POINT_SCALE);
	}

	static ArrType BuildNeutralDefault(Scope<obj_timeline> tl)
	{
		ArrType def = tl->value_default;
		if (tl->parent != global::_app->id && tl->part_of == null_)
		{
			def[e_value_POS_X] = IntType(0);
			def[e_value_POS_Y] = IntType(0);
			def[e_value_POS_Z] = IntType(0);
		}
		return def;
	}

	static IntType EnsureLayerListForTimeline(IntType tlId, IntType layerId)
	{
		AnimLayersState& st = GetState();
		if (st.activeIndex >= 0 && st.activeIndex < st.layers.size() && st.layers[st.activeIndex].id == layerId)
			return ObjType(obj_timeline, tlId)->keyframe_list;

		QHash<IntType, IntType>& perLayer = st.tlLists[tlId];
		if (!perLayer.contains(layerId) || !ds_list_valid(perLayer[layerId]))
			perLayer[layerId] = ds_list_create();
		return perLayer[layerId];
	}

	// Evaluates an arbitrary ds_list of obj_keyframe at `markerPos` using exact Mine-imator easing/seamless-loop logic.
	static void EvalKeyframeListAt(Scope<obj_timeline> tl, IntType kfListId, RealType markerPos, ArrType& outVals, BoolType& outHasAnyKf, BoolType zeroPosWhenEmptyForNonRoot)
	{
		outVals = tl->value_default;
		if (zeroPosWhenEmptyForNonRoot && tl->parent != global::_app->id && tl->part_of == null_)
		{
			outVals[e_value_POS_X] = IntType(0);
			outVals[e_value_POS_Y] = IntType(0);
			outVals[e_value_POS_Z] = IntType(0);
		}

		if (kfListId <= 0 || !ds_list_valid(kfListId) || ds_list_size(kfListId) == IntType(0))
		{
			outHasAnyKf = false;
			return;
		}
		outHasAnyKf = true;

		const IntType n = ds_list_size(kfListId);
		IntType kfCurr = null_;
		IntType kfNext = null_;
		for (IntType k = 0; k < n; k++)
		{
			kfNext = DsList(kfListId).Value(k);
			if (ObjType(obj_keyframe, kfNext)->position > markerPos)
				break;
			kfCurr = kfNext;
		}

		// Compute progress matching tl_update_values_progress
		RealType progress = 0.0;
		if (!(global::_app->timeline_seamless_repeat > 0))
		{
			if (kfCurr > 0 && kfNext > 0 && kfCurr != kfNext)
			{
				RealType d = ObjType(obj_keyframe, kfNext)->position - ObjType(obj_keyframe, kfCurr)->position;
				if (std::abs(d) > 1e-6)
					progress = (markerPos - ObjType(obj_keyframe, kfCurr)->position) / d;
			}
		}
		else
		{
			VarType loopStart = (global::_app->timeline_region_start != null_) ? global::_app->timeline_region_start : VarType(IntType(0));
			VarType loopEnd = (global::_app->timeline_region_start != null_) ? global::_app->timeline_region_end : global::_app->timeline_length;
			BoolType seamless = (global::_app->timeline_seamless_repeat > 0 && markerPos >= loopStart && markerPos < loopEnd);
			if (seamless && n > 1)
			{
				if (kfNext == kfCurr || (kfNext > 0 && ObjType(obj_keyframe, kfNext)->position > loopEnd))
				{
					for (IntType k = 0; k < n; k++)
					{
						IntType kf = DsList(kfListId).Value(k);
						if (ObjType(obj_keyframe, kf)->position >= loopStart && ObjType(obj_keyframe, kf)->position <= loopEnd)
						{
							if (kfNext <= 0 || ObjType(obj_keyframe, kf)->position < ObjType(obj_keyframe, kfNext)->position)
								kfNext = kf;
						}
					}
				}
				else if (kfCurr == null_ || ObjType(obj_keyframe, kfCurr)->position < loopStart)
				{
					for (IntType k = 0; k < n; k++)
					{
						IntType kf = DsList(kfListId).Value(k);
						if (ObjType(obj_keyframe, kf)->position >= loopStart && ObjType(obj_keyframe, kf)->position <= loopEnd)
						{
							if (kfCurr == null_ || ObjType(obj_keyframe, kf)->position > ObjType(obj_keyframe, kfCurr)->position)
								kfCurr = kf;
						}
					}
				}
			}
			if (kfCurr > 0 && kfNext > 0 && kfCurr != kfNext)
			{
				RealType pCurr = ObjType(obj_keyframe, kfCurr)->position;
				RealType pNext = ObjType(obj_keyframe, kfNext)->position;
				if (seamless && pNext < pCurr)
				{
					RealType le = loopEnd.IsAnyReal() ? loopEnd.ToReal() : 0.0;
					RealType ls = loopStart.IsAnyReal() ? loopStart.ToReal() : 0.0;
					pNext = le + (pNext - ls);
				}
				RealType d = pNext - pCurr;
				if (std::abs(d) > 1e-6)
					progress = std::clamp((markerPos - pCurr) / d, 0.0, 1.0);
			}
		}

		BoolType animate = (kfCurr > 0 && kfNext > 0 && kfCurr != kfNext);
		VarType progressEase = 0.0;
		if (animate)
		{
			obj_keyframe* kc = ObjType(obj_keyframe, kfCurr);
			VarType trans = kc->value.Value(e_value_TRANSITION);
			if (trans == /*"bezier"*/ STR(523))
			{
				progressEase = ease_bezier_curve(
					ArrType::From({ IntType(0), IntType(0) }),
					ArrType::From({ kc->value.Value(e_value_EASE_IN_X), kc->value.Value(e_value_EASE_IN_Y) }),
					ArrType::From({ kc->value.Value(e_value_EASE_OUT_X), kc->value.Value(e_value_EASE_OUT_Y) }),
					ArrType::From({ IntType(1), IntType(1) }),
					progress);
			}
			else
			{
				progressEase = ease(trans, progress);
			}

			obj_keyframe* kn = ObjType(obj_keyframe, kfNext);
			for (IntType v = 0; v < e_value_amount; v++)
			{
				if (IsChannelMeta(v))
					continue;
				VarType cval = kc->value.Value(v);
				VarType nval = kn->value.Value(v);
				if (cval == nval)
					outVals[v] = cval;
				else
					outVals[v] = tl_value_interpolate(v, progressEase, cval, nval);
			}
		}
		else if (kfNext > 0)
		{
			obj_keyframe* kn = ObjType(obj_keyframe, kfNext);
			for (IntType v = 0; v < e_value_amount; v++)
			{
				if (!IsChannelMeta(v))
					outVals[v] = kn->value.Value(v);
			}
		}
		else if (kfCurr > 0)
		{
			obj_keyframe* kc = ObjType(obj_keyframe, kfCurr);
			for (IntType v = 0; v < e_value_amount; v++)
			{
				if (!IsChannelMeta(v))
					outVals[v] = kc->value.Value(v);
			}
		}
	}

	static void BlendLayerValues(ArrType& accum, const ArrType& layerVal, const ArrType& defVal, IntType blendMode, RealType w)
	{
		w = std::clamp((double)w, 0.0, 1.0);
		if (w <= 1e-4)
			return;

		for (IntType v = 0; v < e_value_amount; v++)
		{
			if (IsChannelMeta(v))
				continue;

			const VarType& lv = layerVal.Value(v);
			const VarType& dv = defVal.Value(v);
			const VarType& av = accum.Value(v);

			if (blendMode == e_anim_layer_ADDITIVE)
			{
				if (lv == dv)
					continue;
				if (IsChannelColor(v))
				{
					if (w >= 0.9999 || !av.IsAnyReal() || !lv.IsAnyReal())
						accum[v] = lv;
					else
						accum[v] = merge_color(av.ToInt(), lv.ToInt(), w);
				}
				else if (IsChannelDiscrete(v) || !(lv.IsAnyReal() && dv.IsAnyReal() && av.IsAnyReal()))
				{
					if (w >= 0.5)
						accum[v] = lv;
				}
				else if (IsChannelMultiplicative(v))
				{
					RealType lNum = lv.ToReal();
					RealType dNum = dv.ToReal();
					RealType aNum = av.ToReal();
					if (std::abs(lNum - dNum) <= 1e-6)
						continue;
					RealType ratio = (std::abs(dNum) > 1e-4) ? (lNum / dNum) : lNum;
					RealType mult = 1.0 + (ratio - 1.0) * w;
					accum[v] = tl_value_clamp(v, VarType(aNum * mult));
				}
				else
				{
					RealType lNum = lv.ToReal();
					RealType dNum = dv.ToReal();
					RealType aNum = av.ToReal();
					RealType delta = (lNum - dNum) * w;
					if (std::abs(delta) <= 1e-6)
						continue;
					accum[v] = tl_value_clamp(v, VarType(aNum + delta));
				}
			}
			else // OVERRIDE
			{
				if (IsChannelColor(v))
				{
					if (w >= 0.9999 || !av.IsAnyReal() || !lv.IsAnyReal())
						accum[v] = lv;
					else
						accum[v] = merge_color(av.ToInt(), lv.ToInt(), w);
				}
				else if (IsChannelDiscrete(v) || !(lv.IsAnyReal() && av.IsAnyReal()))
				{
					if (w >= 0.5)
						accum[v] = lv;
				}
				else
				{
					RealType lNum = lv.ToReal();
					RealType aNum = av.ToReal();
					RealType res = aNum + (lNum - aNum) * w;
					accum[v] = tl_value_clamp(v, VarType(res));
				}
			}
		}
	}

	// =========================================================================
	// Public Hooks
	// =========================================================================
	void anim_layers_reset()
	{
		AnimLayersState& st = GetState();
		// Destroy any leftover inactive layer lists safely
		for (auto tlIt = st.tlLists.begin(); tlIt != st.tlLists.end(); ++tlIt)
		{
			for (auto lIt = tlIt.value().begin(); lIt != tlIt.value().end(); ++lIt)
			{
				IntType lid = lIt.value();
				if (lid > 0 && ds_list_valid(lid))
					ds_list_destroy(lid);
			}
		}
		st.tlLists.clear();
		st.historySnapshots.clear();
		st.histActiveLayerId.clear();
		st.historySuppressDepth = 0;
		st.inHistoryReplay = false;
		st.panelResizing = false;
		st.menuResizeMask = 0;
		st.menuJustFinishedResize = false;
		st.ResetToBase();
	}

	void anim_layers_on_timeline_destroy(IntType tlId)
	{
		AnimLayersState& st = GetState();
		if (!st.tlLists.contains(tlId))
			return;
		QHash<IntType, IntType> perLayer = st.tlLists.take(tlId);
		for (auto it = perLayer.begin(); it != perLayer.end(); ++it)
		{
			IntType lid = it.value();
			if (lid <= 0 || !ds_list_valid(lid))
				continue;
			for (IntType k = 0; k < ds_list_size(lid); k++)
			{
				IntType kfId = (IntType)DsList(lid).Value(k);
				if (kfId > 0 && instance_exists(kfId))
				{
					withOne (obj_keyframe, kfId, noone)
						instance_destroy(ScopeAny(self));
				}
			}
			ds_list_destroy(lid);
		}
	}

	BoolType anim_layers_timeline_has_any_keyframes(IntType tlId)
	{
		if (tlId <= 0 || !instance_exists(tlId))
			return false;
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		if (tlObj && ds_list_valid(tlObj->keyframe_list) && ds_list_size(tlObj->keyframe_list) > 0)
			return true;
		AnimLayersState& st = GetState();
		if (!st.tlLists.contains(tlId))
			return false;
		const QHash<IntType, IntType>& perLayer = st.tlLists[tlId];
		for (auto it = perLayer.constBegin(); it != perLayer.constEnd(); ++it)
		{
			if (it.value() > 0 && ds_list_valid(it.value()) && ds_list_size(it.value()) > 0)
				return true;
		}
		return false;
	}

	BoolType anim_layers_is_active_locked()
	{
		AnimLayersState& st = GetState();
		if (st.activeIndex < 0 || st.activeIndex >= st.layers.size())
			return false;
		return st.layers[st.activeIndex].locked;
	}

	BoolType anim_layers_has_active_stack()
	{
		AnimLayersState& st = GetState();
		return (st.layers.size() > 1) || st.layers[0].muted;
	}

	static ArrType EvalOtherLayersAt(Scope<obj_timeline> tl, RealType pos, IntType excludeLayerIdx)
	{
		AnimLayersState& st = GetState();
		const ArrType defVal = BuildNeutralDefault(tl);
		ArrType accum = defVal;
		const int nLayers = st.layers.size();
		bool anySolo = false;
		for (int i = 0; i < nLayers; i++)
			if (st.layers[i].solo) { anySolo = true; break; }

		for (int i = 0; i < nLayers; i++)
		{
			if (i == excludeLayerIdx)
				continue;
			const AnimLayer& layer = st.layers[i];
			if (layer.muted || (anySolo && !layer.solo))
				continue;

			IntType kfListId = (i == st.activeIndex)
				? tl->keyframe_list
				: st.tlLists.value(tl->id).value(layer.id, -1);

			ArrType layerVal;
			BoolType hasKf = false;
			EvalKeyframeListAt(tl, kfListId, pos, layerVal, hasKf, true);

			if (!hasKf)
				continue;
			if (i == 0)
				accum = layerVal;
			else
				BlendLayerValues(accum, layerVal, defVal, layer.blendMode, layer.weight);
		}
		return accum;
	}

	VarType anim_layers_convert_keyframe_write(IntType tlId, RealType kfPos, VarType vid, VarType targetFinalVal)
	{
		AnimLayersState& st = GetState();
		if (st.activeIndex <= 0 || st.activeIndex >= st.layers.size() || !instance_exists(tlId))
			return targetFinalVal;

		IntType v = vid.ToInt();
		if (v < 0 || v >= e_value_amount || IsChannelMeta(v))
			return targetFinalVal;

		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		if (!tlObj)
			return targetFinalVal;

		const ArrType defArr = BuildNeutralDefault(Scope<obj_timeline>(tlObj));
		const ArrType otherArr = EvalOtherLayersAt(Scope<obj_timeline>(tlObj), kfPos, st.activeIndex);
		const VarType& dv = defArr.Value(v);
		const VarType& bv = otherArr.Value(v);

		if (IsChannelColor(v) || IsChannelDiscrete(v) || !(targetFinalVal.IsAnyReal() && dv.IsAnyReal() && bv.IsAnyReal()))
			return (targetFinalVal == bv) ? dv : targetFinalVal;

		if (IsChannelMultiplicative(v))
		{
			RealType bNum = bv.ToReal();
			RealType dNum = dv.ToReal();
			RealType tNum = targetFinalVal.ToReal();
			if (std::abs(tNum - bNum) <= 1e-6)
				return dv;
			RealType res = (std::abs(bNum) > 1e-4) ? (dNum * (tNum / bNum)) : tNum;
			return VarType(std::max(0.0001, res));
		}

		RealType delta = targetFinalVal.ToReal() - bv.ToReal();
		if (std::abs(delta) <= 1e-6)
			return dv;
		return VarType(dv.ToReal() + delta);
	}

	VarType anim_layers_clamp_keyframe_write(VarType vid, VarType nval)
	{
		if (GetState().activeIndex <= 0)
			return tl_value_clamp(vid, nval);
		IntType v = vid.ToInt();
		if (IsChannelMultiplicative(v) && nval.IsAnyReal())
			return VarType(std::max(0.0001, nval.ToReal()));
		return nval;
	}

	void anim_layers_fill_new_keyframe(Scope<obj_timeline> tl, IntType kfId, RealType pos)
	{
		AnimLayersState& st = GetState();
		if (st.activeIndex <= 0 || st.activeIndex >= st.layers.size())
			return;
		if (kfId <= 0 || !instance_exists(kfId))
			return;

		// Initialize brand-new keyframe on any upper layer strictly from this layer's own evaluated curve
		// (neutral zero-delta if the layer has no keyframes yet on this timeline) so we never copy Base!
		ArrType layerOnlyVals;
		BoolType hasAny = false;
		EvalKeyframeListAt(tl, tl->keyframe_list, pos, layerOnlyVals, hasAny, true);

		obj_keyframe* kfObj = ObjType(obj_keyframe, kfId);
		if (kfObj->value.Value(e_value_SOUND_OBJ) != null_)
		{
			IntType sobj = kfObj->value.Value(e_value_SOUND_OBJ).ToInt();
			if (instance_exists(sobj))
				idInt(sobj, count)--;
		}
		for (IntType v = 0; v < e_value_amount; v++)
			kfObj->value[v] = layerOnlyVals.Value(v);
		if (kfObj->value.Value(e_value_SOUND_OBJ) != null_)
		{
			IntType sobj = kfObj->value.Value(e_value_SOUND_OBJ).ToInt();
			if (instance_exists(sobj))
				idInt(sobj, count)++;
		}
	}

	void anim_layers_evaluate_timeline(Scope<obj_timeline> tl)
	{
		if (!anim_layers_has_active_stack())
			return;

		AnimLayersState& st = GetState();
		const int nLayers = st.layers.size();
		const RealType marker = global::_app->timeline_marker;
		const ArrType defVal = BuildNeutralDefault(tl);
		ArrType accum = defVal;
		bool anySolo = false;
		for (int i = 0; i < nLayers; i++)
			if (st.layers[i].solo) { anySolo = true; break; }

		QVector<IntType> activeLists;
		QVector<IntType> activeModes;
		QVector<RealType> activeWeights;
		activeLists.reserve(nLayers);
		activeModes.reserve(nLayers);
		activeWeights.reserve(nLayers);

		for (int i = 0; i < nLayers; i++)
		{
			const AnimLayer& layer = st.layers[i];
			if (layer.muted || (anySolo && !layer.solo))
				continue;

			IntType kfListId = (i == st.activeIndex)
				? tl->keyframe_list
				: st.tlLists.value(tl->id).value(layer.id, -1);

			activeLists.append(kfListId);
			activeModes.append(layer.blendMode);
			activeWeights.append(layer.weight);

			ArrType layerVal;
			BoolType hasKf = false;
			EvalKeyframeListAt(tl, kfListId, marker, layerVal, hasKf, true);

			if (!hasKf)
				continue;
			if (i == 0)
				accum = layerVal;
			else
				BlendLayerValues(accum, layerVal, defVal, layer.blendMode, layer.weight);
		}

		tl_ext_evaluate_layer_stack(tl->id, activeLists, activeModes, activeWeights, marker);

		BoolType changed = false;
		for (IntType v = 0; v < e_value_amount; v++)
		{
			if (IsChannelMeta(v))
				continue;
			if (tl->value.Value(v) != accum.Value(v))
			{
				tl->value[v] = accum.Value(v);
				changed = true;
			}
		}
		if (changed)
			tl->update_matrix = true;
	}

	void anim_layers_extend_length(VarType& len)
	{
		AnimLayersState& st = GetState();
		if (st.layers.size() <= 1)
			return;

		withAll (obj_timeline, noone)
		{
			if (!st.tlLists.contains(self->id))
				continue;
			const QHash<IntType, IntType>& perLayer = st.tlLists[self->id];
			for (auto it = perLayer.constBegin(); it != perLayer.constEnd(); ++it)
			{
				IntType kfListId = it.value();
				if (kfListId <= 0 || !ds_list_valid(kfListId))
					continue;
				IntType sz = ds_list_size(kfListId);
				if (sz == IntType(0))
					continue;
				if (self->type == e_tl_type_AUDIO)
				{
					for (IntType k = 0; k < sz; k++)
					{
						IntType kfId = (IntType)DsList(kfListId).Value(k);
						len = max({ len, ObjType(obj_keyframe, kfId)->position + tl_keyframe_length(kfId) });
					}
				}
				else
				{
					IntType lastKf = (IntType)DsList(kfListId).Value(sz - 1);
					len = max({ len, ObjType(obj_keyframe, lastKf)->position });
				}
			}
		}
	}

	// =========================================================================
	// Layer Management Operations
	// =========================================================================
	IntType anim_layers_count()
	{
		return GetState().layers.size();
	}

	IntType anim_layers_get_active_index()
	{
		return GetState().activeIndex;
	}

	static void SwapTimelinesToLayer(IntType newIndex, BoolType clearSelection)
	{
		AnimLayersState& st = GetState();
		if (newIndex < 0 || newIndex >= st.layers.size() || newIndex == st.activeIndex)
			return;

		const IntType oldLayerId = st.layers[st.activeIndex].id;
		const IntType newLayerId = st.layers[newIndex].id;

		if (clearSelection)
			tl_keyframes_deselect_all();

		withAll (obj_timeline, noone)
		{
			st.tlLists[self->id][oldLayerId] = self->keyframe_list;
			IntType targetList = -1;
			if (st.tlLists[self->id].contains(newLayerId) && ds_list_valid(st.tlLists[self->id][newLayerId]))
				targetList = st.tlLists[self->id].take(newLayerId);
			else
				targetList = ds_list_create();
			self->keyframe_list = targetList;
			self->keyframe_current = null_;
			self->keyframe_next = null_;
			self->keyframe_select = null_;
			self->keyframe_select_amount = IntType(0);
		}

		st.activeIndex = newIndex;
	}

	static void RefreshAllTimelines(ScopeAny self)
	{
		withAll (obj_timeline, noone)
		{
			self->update_matrix = true;
			tl_update_values(ScopeAny(self));
		}
		tl_update_length();
		tl_update_matrix(self);
		if (global::_app)
		{
			withOne (app, global::_app->id, self->id)
				app_update_tl_edit(ScopeAny(self));
		}
		global::render_samples = -IntType(1);
	}

	void anim_layers_set_active(ScopeAny self, IntType index)
	{
		AnimLayersState& st = GetState();
		if (index < 0 || index >= st.layers.size() || index == st.activeIndex)
			return;
		SwapTimelinesToLayer(index, true);
		RefreshAllTimelines(self);
	}

	static void DestroyKeyframeSafely(IntType kfId)
	{
		if (kfId <= 0 || !instance_exists(kfId))
			return;
		withOne (obj_keyframe, kfId, noone)
			instance_destroy(ScopeAny(self));
	}

	static IntType SpawnKeyframeFromSnapshot(IntType tlId, const SavedLayerKeyframe& sk)
	{
		IntType newKf = (new obj_keyframe)->id;
		withOne (obj_keyframe, newKf, tlId)
		{
			self->position = sk.position;
			self->loaded = true;
			self->timeline = tlId;
			self->selected = sk.selected ? 1.0 : 0.0;
			self->sound_play_index = null_;
			for (IntType v = 0; v < e_value_amount && v < sk.values.size(); v++)
			{
				const VarType& vv = sk.values[(int)v];
				self->value[v] = vv.IsArray() ? VarType(array_copy_1d(vv)) : vv;
			}
			if (self->value.Value(e_value_SOUND_OBJ) != null_)
			{
				IntType sobj = self->value.Value(e_value_SOUND_OBJ).ToInt();
				if (instance_exists(sobj))
					idInt(sobj, count)++;
			}
		}
		tl_ext_restore_kf_shared(newKf, sk.extData);
		return newKf;
	}

	static AnimLayersSnapshot CaptureSnapshot()
	{
		AnimLayersState& st = GetState();
		AnimLayersSnapshot snap;
		snap.layers = st.layers;
		snap.activeIndex = st.activeIndex;
		snap.nextId = st.nextId;

		const IntType activeLayerId = (st.activeIndex >= 0 && st.activeIndex < st.layers.size()) ? st.layers[st.activeIndex].id : IntType(0);
		withAll (obj_timeline, noone)
		{
			QString saveKey = self->save_id.Str().QStr();
			QHash<IntType, QVector<SavedLayerKeyframe>> perLayer;
			for (const AnimLayer& layer : st.layers)
			{
				IntType listId = (layer.id == activeLayerId) ? self->keyframe_list : st.tlLists.value(self->id).value(layer.id, -1);
				if (listId <= 0 || !ds_list_valid(listId))
					continue;
				IntType sz = ds_list_size(listId);
				if (sz <= 0)
					continue;
				QVector<SavedLayerKeyframe> kfs;
				kfs.reserve((int)sz);
				for (IntType k = 0; k < sz; k++)
				{
					IntType kfId = (IntType)DsList(listId).Value(k);
					if (kfId <= 0 || !instance_exists(kfId))
						continue;
					obj_keyframe* kfObj = ObjType(obj_keyframe, kfId);
					if (!kfObj)
						continue;
					SavedLayerKeyframe sk;
					sk.position = kfObj->position;
					sk.selected = (kfObj->selected > 0);
					sk.extData = tl_ext_clone_kf_shared(kfId);
					sk.values.resize((int)e_value_amount);
					for (IntType v = 0; v < e_value_amount; v++)
					{
						VarType vv = kfObj->value.Value(v);
						sk.values[(int)v] = vv.IsArray() ? VarType(array_copy_1d(vv)) : vv;
					}
					kfs.append(sk);
				}
				if (!kfs.isEmpty())
					perLayer[layer.id] = kfs;
			}
			if (!perLayer.isEmpty())
				snap.tlKeyframes[saveKey] = perLayer;
		}
		return snap;
	}

	static void RestoreSnapshot(const AnimLayersSnapshot& snap)
	{
		if (snap.layers.isEmpty())
			return;

		tl_keyframes_deselect_all();
		AnimLayersState& st = GetState();

		// 1. Destroy all inactive layer keyframe lists
		for (auto tlIt = st.tlLists.begin(); tlIt != st.tlLists.end(); ++tlIt)
		{
			for (auto lIt = tlIt.value().begin(); lIt != tlIt.value().end(); ++lIt)
			{
				IntType lid = lIt.value();
				if (lid > 0 && ds_list_valid(lid))
				{
					for (IntType k = 0; k < ds_list_size(lid); k++)
						DestroyKeyframeSafely((IntType)DsList(lid).Value(k));
					ds_list_destroy(lid);
				}
			}
		}
		st.tlLists.clear();

		// 2. Clear active layer keyframe lists across all timelines
		withAll (obj_timeline, noone)
		{
			if (self->keyframe_list > 0 && ds_list_valid(self->keyframe_list))
			{
				for (IntType k = 0; k < ds_list_size(self->keyframe_list); k++)
					DestroyKeyframeSafely((IntType)DsList(self->keyframe_list).Value(k));
				ds_list_clear(self->keyframe_list);
			}
			else
			{
				self->keyframe_list = ds_list_create();
			}
			self->keyframe_current = null_;
			self->keyframe_next = null_;
			self->keyframe_select = null_;
			self->keyframe_select_amount = IntType(0);
		}

		// 3. Restore layer stack & active index (never rewind nextId so IDs stay unique)
		st.layers = snap.layers;
		st.activeIndex = std::clamp((int)snap.activeIndex, 0, (int)st.layers.size() - 1);
		st.nextId = std::max(st.nextId, snap.nextId);
		st.renamingLayerId = -1;
		const IntType activeLayerId = st.layers[st.activeIndex].id;

		// 4. Recreate keyframes per timeline across active & inactive layers
		withAll (obj_timeline, noone)
		{
			QString saveKey = self->save_id.Str().QStr();
			auto tlIt = snap.tlKeyframes.constFind(saveKey);
			if (tlIt == snap.tlKeyframes.constEnd())
				continue;
			const QHash<IntType, QVector<SavedLayerKeyframe>>& perLayer = tlIt.value();
			for (const AnimLayer& layer : st.layers)
			{
				auto lIt = perLayer.constFind(layer.id);
				if (lIt == perLayer.constEnd() || lIt.value().isEmpty())
					continue;
				if (layer.id == activeLayerId)
				{
					for (const SavedLayerKeyframe& sk : lIt.value())
					{
						IntType newKf = SpawnKeyframeFromSnapshot(self->id, sk);
						ds_list_add({ self->keyframe_list, newKf });
						if (sk.selected)
						{
							self->keyframe_select = newKf;
							self->keyframe_select_amount++;
						}
					}
				}
				else
				{
					IntType listId = ds_list_create();
					for (const SavedLayerKeyframe& sk : lIt.value())
						ds_list_add({ listId, SpawnKeyframeFromSnapshot(self->id, sk) });
					st.tlLists[self->id][layer.id] = listId;
				}
			}
		}

		if (global::_app)
		{
			global::_app->project_changed = true;
			RefreshAllTimelines(ScopeAny(global::_app->id));
		}
	}

	static void PushLayerHistory(const AnimLayersSnapshot& beforeSnap)
	{
		AnimLayersState& st = GetState();
		if (st.inHistoryReplay || !global::_app)
			return;
		const AnimLayersSnapshot afterSnap = CaptureSnapshot();
		IntType hobj = history_set(ScopeAny(global::_app->id), kScriptIdAnimLayerHistory);
		AnimLayerHistoryPair pair;
		pair.beforeSnap = beforeSnap;
		pair.afterSnap = afterSnap;
		st.historySnapshots[hobj] = pair;
		st.histActiveLayerId[hobj] = afterSnap.layers[std::clamp((int)afterSnap.activeIndex, 0, (int)afterSnap.layers.size() - 1)].id;
		global::_app->project_changed = true;
	}

	struct LayerHistoryCommitGuard
	{
		bool active = false;
		bool committed = false;
		AnimLayersSnapshot beforeSnap;

		void Begin()
		{
			AnimLayersState& st = GetState();
			if (st.historySuppressDepth == 0 && !st.inHistoryReplay && global::_app)
			{
				active = true;
				beforeSnap = CaptureSnapshot();
				st.historySuppressDepth++;
			}
		}

		void Commit()
		{
			committed = true;
		}

		~LayerHistoryCommitGuard()
		{
			if (active)
			{
				AnimLayersState& st = GetState();
				st.historySuppressDepth = std::max<IntType>(0, st.historySuppressDepth - 1);
				if (committed)
					PushLayerHistory(beforeSnap);
			}
		}
	};

	void action_anim_layers_history(ScopeAny self)
	{
		(void)self;
		AnimLayersState& st = GetState();
		IntType hobj = (IntType)global::history_data;
		auto it = st.historySnapshots.constFind(hobj);
		if (it == st.historySnapshots.constEnd())
			return;

		st.inHistoryReplay = true;
		if (global::_app && global::_app->history_undo > 0)
			RestoreSnapshot(it.value().beforeSnap);
		else
			RestoreSnapshot(it.value().afterSnap);
		st.inHistoryReplay = false;
	}

	void anim_layers_on_history_create(IntType histId)
	{
		AnimLayersState& st = GetState();
		if (!st.layers.isEmpty() && st.activeIndex >= 0 && st.activeIndex < st.layers.size())
			st.histActiveLayerId[histId] = st.layers[st.activeIndex].id;
	}

	void anim_layers_on_history_destroy(IntType histId)
	{
		AnimLayersState& st = GetState();
		st.histActiveLayerId.remove(histId);
		st.historySnapshots.remove(histId);
	}

	void anim_layers_sync_for_history(IntType histId, BoolType isUndo)
	{
		(void)isUndo;
		AnimLayersState& st = GetState();
		if (histId <= 0 || !instance_exists(histId))
			return;
		obj_history* hObj = ObjType(obj_history, histId);
		if (hObj && hObj->script == kScriptIdAnimLayerHistory)
			return;
		auto it = st.histActiveLayerId.constFind(histId);
		if (it == st.histActiveLayerId.constEnd())
			return;
		const IntType targetLayerId = it.value();
		IntType targetIdx = -1;
		for (int i = 0; i < st.layers.size(); i++)
		{
			if (st.layers[i].id == targetLayerId)
			{
				targetIdx = i;
				break;
			}
		}
		if (targetIdx >= 0 && targetIdx != st.activeIndex)
		{
			SwapTimelinesToLayer(targetIdx, true);
			if (global::_app)
				RefreshAllTimelines(ScopeAny(global::_app->id));
		}
	}

	BoolType anim_layers_menu_block_close()
	{
		AnimLayersState& st = GetState();
		if (st.menuResizeMask != 0)
			return true;
		if (st.menuJustFinishedResize)
		{
			st.menuJustFinishedResize = false;
			return true;
		}
		return false;
	}

	IntType anim_layers_add(ScopeAny self, IntType blendMode)
	{
		LayerHistoryCommitGuard hist;
		hist.Begin();
		AnimLayersState& st = GetState();
		IntType id = st.nextId++;
		AnimLayer layer;
		layer.id = id;
		layer.name = StringType(QString("Layer %1").arg(id));
		layer.blendMode = (blendMode == e_anim_layer_OVERRIDE) ? e_anim_layer_OVERRIDE : e_anim_layer_ADDITIVE;
		layer.weight = 1.0;

		IntType insertIdx = std::clamp((int)st.activeIndex + 1, 1, (int)st.layers.size());
		st.layers.insert(insertIdx, layer);

		withAll (obj_timeline, noone)
			st.tlLists[self->id][id] = ds_list_create();

		anim_layers_set_active(self, insertIdx);
		hist.Commit();
		return insertIdx;
	}

	void anim_layers_delete(ScopeAny self, IntType index)
	{
		AnimLayersState& st = GetState();
		if (index <= 0 || index >= st.layers.size())
			return;

		LayerHistoryCommitGuard hist;
		hist.Begin();
		const IntType delId = st.layers[index].id;
		if (st.activeIndex == index)
			SwapTimelinesToLayer(index - 1, true);
		else if (st.activeIndex > index)
			st.activeIndex--;

		withAll (obj_timeline, noone)
		{
			if (!st.tlLists.contains(self->id))
				continue;
			if (st.tlLists[self->id].contains(delId))
			{
				IntType lid = st.tlLists[self->id].take(delId);
				if (lid > 0 && ds_list_valid(lid))
				{
					for (IntType k = 0; k < ds_list_size(lid); k++)
					{
						IntType kfId = (IntType)DsList(lid).Value(k);
						if (kfId > 0 && instance_exists(kfId))
						{
							withOne (obj_keyframe, kfId, noone)
								instance_destroy(ScopeAny(self));
						}
					}
					ds_list_destroy(lid);
				}
			}
		}

		st.layers.remove(index);
		if (st.renamingLayerId == delId)
			st.renamingLayerId = -1;
		RefreshAllTimelines(self);
		hist.Commit();
	}

	void anim_layers_duplicate(ScopeAny self, IntType index)
	{
		AnimLayersState& st = GetState();
		if (index < 0 || index >= st.layers.size())
			return;

		LayerHistoryCommitGuard hist;
		hist.Begin();
		const AnimLayer src = st.layers[index];
		const IntType newId = st.nextId++;
		AnimLayer dst = src;
		dst.id = newId;
		dst.name = StringType(src.name.QStr() + " Copy");
		dst.locked = false;

		const IntType insertIdx = index + 1;
		st.layers.insert(insertIdx, dst);
		if (st.activeIndex >= insertIdx)
			st.activeIndex++;

		withAll (obj_timeline, noone)
		{
			IntType srcList = EnsureLayerListForTimeline(self->id, src.id);
			IntType dstList = ds_list_create();
			if (srcList > 0 && ds_list_valid(srcList))
			{
				for (IntType k = 0; k < ds_list_size(srcList); k++)
				{
					IntType skf = (IntType)DsList(srcList).Value(k);
					if (skf <= 0 || !instance_exists(skf))
						continue;
					obj_keyframe* sObj = ObjType(obj_keyframe, skf);
					IntType nkf = (new obj_keyframe)->id;
					obj_keyframe* dObj = ObjType(obj_keyframe, nkf);
					dObj->position = sObj->position;
					dObj->timeline = self->id;
					dObj->selected = false;
					dObj->sound_play_index = null_;
					dObj->loaded = false;
					for (IntType v = 0; v < e_value_amount; v++)
						dObj->value[v] = sObj->value.Value(v);
					if (dObj->value.Value(e_value_SOUND_OBJ) != null_)
					{
						IntType sobj = dObj->value.Value(e_value_SOUND_OBJ).ToInt();
						if (instance_exists(sobj))
							idInt(sobj, count)++;
					}
					tl_ext_copy_keyframe(skf, nkf);
					ds_list_add({ dstList, nkf });
				}
			}
			st.tlLists[self->id][newId] = dstList;
		}

		anim_layers_set_active(self, insertIdx);
		hist.Commit();
	}

	void anim_layers_move(ScopeAny self, IntType index, IntType delta)
	{
		AnimLayersState& st = GetState();
		IntType target = index + delta;
		if (index <= 0 || index >= st.layers.size() || target <= 0 || target >= st.layers.size() || index == target)
			return;

		LayerHistoryCommitGuard hist;
		hist.Begin();
		std::swap(st.layers[index], st.layers[target]);
		if (st.activeIndex == index) st.activeIndex = target;
		else if (st.activeIndex == target) st.activeIndex = index;

		RefreshAllTimelines(self);
		hist.Commit();
	}

	void anim_layers_merge_down(ScopeAny self, IntType index)
	{
		AnimLayersState& st = GetState();
		if (index <= 0 || index >= st.layers.size())
			return;

		const AnimLayer upper = st.layers[index];
		const AnimLayer lower = st.layers[index - 1];
		if (lower.locked)
			return;

		LayerHistoryCommitGuard hist;
		hist.Begin();

		if (!upper.muted)
		{
			withAll (obj_timeline, noone)
			{
				IntType upList = EnsureLayerListForTimeline(self->id, upper.id);
				IntType lowList = EnsureLayerListForTimeline(self->id, lower.id);
				if (upList <= 0 || !ds_list_valid(upList) || ds_list_size(upList) == 0)
					continue;

				QSet<IntType> posSet;
				QHash<IntType, IntType> lowAtPos;
				for (IntType k = 0; k < ds_list_size(lowList); k++)
				{
					IntType kfId = (IntType)DsList(lowList).Value(k);
					IntType p = (IntType)std::llround((double)ObjType(obj_keyframe, kfId)->position);
					posSet.insert(p);
					lowAtPos[p] = kfId;
				}
				for (IntType k = 0; k < ds_list_size(upList); k++)
				{
					IntType kfId = (IntType)DsList(upList).Value(k);
					posSet.insert((IntType)std::llround((double)ObjType(obj_keyframe, kfId)->position));
				}

				QVector<IntType> sortedPos = QVector<IntType>::fromList(posSet.values());
				std::sort(sortedPos.begin(), sortedPos.end());
				const ArrType defVal = BuildNeutralDefault(Scope<obj_timeline>(self));

				// Precompute blended values AND TlExtData at all positions BEFORE modifying lowList!
				QVector<ArrType> bakedVals(sortedPos.size());
				QVector<std::shared_ptr<void>> bakedExts(sortedPos.size());
				for (int pi = 0; pi < sortedPos.size(); pi++)
				{
					RealType p = (RealType)sortedPos[pi];
					ArrType lowVal;
					BoolType hasLow = false;
					EvalKeyframeListAt(Scope<obj_timeline>(self), lowList, p, lowVal, hasLow, true);

					ArrType upVal;
					BoolType hasUp = false;
					EvalKeyframeListAt(Scope<obj_timeline>(self), upList, p, upVal, hasUp, true);

					ArrType merged = lowVal;
					if (hasUp)
						BlendLayerValues(merged, upVal, defVal, upper.blendMode, upper.weight);
					bakedVals[pi] = merged;
					bakedExts[pi] = tl_ext_eval_merge_down(self->id, lowList, upList, p, upper.blendMode, upper.weight);
				}

				// Write baked values & blended TlExtData into lowList keyframes
				for (int pi = 0; pi < sortedPos.size(); pi++)
				{
					IntType ip = sortedPos[pi];
					IntType kfId = lowAtPos.value(ip, null_);
					if (kfId == null_)
					{
						kfId = (new obj_keyframe)->id;
						obj_keyframe* kObj = ObjType(obj_keyframe, kfId);
						kObj->position = (RealType)ip;
						kObj->timeline = self->id;
						kObj->selected = false;
						kObj->sound_play_index = null_;
						for (IntType v = 0; v < e_value_amount; v++)
							kObj->value[v] = bakedVals[pi].Value(v);
						if (kObj->value.Value(e_value_SOUND_OBJ) != null_)
						{
							IntType newSobj = kObj->value.Value(e_value_SOUND_OBJ).ToInt();
							if (instance_exists(newSobj))
								idInt(newSobj, count)++;
						}
						// Insert sorted into lowList
						IntType insIdx = 0;
						while (insIdx < ds_list_size(lowList) && ObjType(obj_keyframe, DsList(lowList).Value(insIdx))->position < (RealType)ip)
							insIdx++;
						ds_list_insert(lowList, insIdx, kfId);
					}
					else
					{
						obj_keyframe* kObj = ObjType(obj_keyframe, kfId);
						if (kObj->value.Value(e_value_SOUND_OBJ) != null_)
						{
							IntType oldSobj = kObj->value.Value(e_value_SOUND_OBJ).ToInt();
							if (instance_exists(oldSobj))
								idInt(oldSobj, count)--;
						}
						for (IntType v = 0; v < e_value_amount; v++)
						{
							if (!IsChannelMeta(v))
								kObj->value[v] = bakedVals[pi].Value(v);
						}
						if (kObj->value.Value(e_value_SOUND_OBJ) != null_)
						{
							IntType newSobj = kObj->value.Value(e_value_SOUND_OBJ).ToInt();
							if (instance_exists(newSobj))
								idInt(newSobj, count)++;
						}
					}
					if (bakedExts[pi])
						tl_ext_restore_kf_shared(kfId, bakedExts[pi]);
				}
			}
		}

		anim_layers_delete(self, index);
		if (index - 1 >= 0 && index - 1 < st.layers.size())
			anim_layers_set_active(self, index - 1);
		hist.Commit();
	}

	// =========================================================================
	// Project Save & Load Persistence
	// =========================================================================
	void anim_layers_prepare_save()
	{
		AnimLayersState& st = GetState();
		st.savedActiveBeforeSave = st.activeIndex;
		if (st.activeIndex != 0)
			SwapTimelinesToLayer(0, false);
	}

	void anim_layers_finish_save()
	{
		AnimLayersState& st = GetState();
		if (st.savedActiveBeforeSave > 0 && st.savedActiveBeforeSave < st.layers.size() && st.activeIndex != st.savedActiveBeforeSave)
			SwapTimelinesToLayer(st.savedActiveBeforeSave, false);
	}

	void anim_layers_save_project_json()
	{
		AnimLayersState& st = GetState();
		const AnimLayer& base = st.layers[0];
		bool isPureDefault = (st.layers.size() <= 1 && !base.muted && !base.solo && !base.locked && std::abs(base.weight - 1.0) < 1e-4 && base.name == StringType("Base"));
		if (isPureDefault)
			return;

		json_save_array_start({ StringType("anim_layers") });
		for (const AnimLayer& l : st.layers)
		{
			json_save_object_start();
			json_save_var(StringType("id"), l.id);
			json_save_var(StringType("name"), json_string_encode(l.name));
			json_save_var(StringType("blend_mode"), l.blendMode);
			json_save_var(StringType("weight"), l.weight);
			json_save_var_bool(StringType("muted"), l.muted);
			json_save_var_bool(StringType("solo"), l.solo);
			json_save_var_bool(StringType("locked"), l.locked);
			json_save_object_done();
		}
		json_save_array_done();
		json_save_var(StringType("anim_layers_active"), st.savedActiveBeforeSave);
	}

	void anim_layers_load_project_json(VarType timelineMap)
	{
		anim_layers_reset();
		if (!ds_map_valid(timelineMap))
			return;

		AnimLayersState& st = GetState();
		VarType arrList = DsMap(timelineMap).Value(StringType("anim_layers"));
		if (ds_list_valid(arrList) && ds_list_size((IntType)arrList) > 0)
		{
			st.layers.clear();
			IntType maxId = 0;
			for (IntType i = 0; i < ds_list_size((IntType)arrList); i++)
			{
				VarType lm = DsList((IntType)arrList).Value(i);
				if (!ds_map_valid(lm))
					continue;
				AnimLayer l;
				l.id = (IntType)value_get_real(DsMap(lm).Value(StringType("id")), i);
				l.name = value_get_string(DsMap(lm).Value(StringType("name")), StringType(i == 0 ? "Base" : "Layer"));
				IntType defMode = (i == 0 ? e_anim_layer_OVERRIDE : e_anim_layer_ADDITIVE);
				IntType parsedMode = (IntType)value_get_real(DsMap(lm).Value(StringType("blend_mode")), defMode);
				l.blendMode = (i == 0) ? e_anim_layer_OVERRIDE : ((parsedMode == e_anim_layer_OVERRIDE) ? e_anim_layer_OVERRIDE : e_anim_layer_ADDITIVE);
				l.weight = std::clamp((double)value_get_real(DsMap(lm).Value(StringType("weight")), 1.0), 0.0, 1.0);
				l.muted = value_get_real(DsMap(lm).Value(StringType("muted")), false) > 0;
				l.solo = value_get_real(DsMap(lm).Value(StringType("solo")), false) > 0;
				l.locked = value_get_real(DsMap(lm).Value(StringType("locked")), false) > 0;
				st.layers.append(l);
				maxId = std::max(maxId, l.id);
			}
			if (st.layers.isEmpty())
				st.ResetToBase();
			st.nextId = maxId + 1;
			st.pendingLoadActive = std::clamp((int)value_get_real(DsMap(timelineMap).Value(StringType("anim_layers_active")), 0), 0, (int)st.layers.size() - 1);
		}
	}

	void anim_layers_save_tl_json(IntType tlId)
	{
		AnimLayersState& st = GetState();
		if (st.layers.size() <= 1)
			return;
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		if (!tlObj)
			return;

		bool anyNonEmpty = false;
		for (int i = 1; i < st.layers.size(); i++)
		{
			IntType lid = st.layers[i].id;
			IntType listId = (i == st.activeIndex) ? tlObj->keyframe_list : st.tlLists.value(tlId).value(lid, -1);
			if (listId > 0 && ds_list_valid(listId) && ds_list_size(listId) > 0)
			{
				anyNonEmpty = true;
				break;
			}
		}
		if (!anyNonEmpty)
			return;

		json_save_object_start({ StringType("layer_keyframes") });
		for (int i = 1; i < st.layers.size(); i++)
		{
			IntType lid = st.layers[i].id;
			IntType listId = (i == st.activeIndex) ? tlObj->keyframe_list : st.tlLists.value(tlId).value(lid, -1);
			if (listId <= 0 || !ds_list_valid(listId) || ds_list_size(listId) == 0)
				continue;

			json_save_object_start({ string(lid) });
			for (IntType k = 0; k < ds_list_size(listId); k++)
			{
				IntType kfId = (IntType)DsList(listId).Value(k);
				withOne (obj_keyframe, kfId, tlId)
				{
					keyframe_update_item_name(self);
					project_save_values(string(self->position), self->value, tlObj->value_default);
				}
			}
			json_save_object_done();
		}
		json_save_object_done();
	}

	void anim_layers_load_tl_json(IntType tlId, VarType tlMap)
	{
		if (!ds_map_valid(tlMap) || !instance_exists(tlId))
			return;
		VarType layerKfsMap = DsMap(tlMap).Value(StringType("layer_keyframes"));
		if (!ds_map_valid(layerKfsMap))
			return;

		AnimLayersState& st = GetState();
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		VarType lkey = ds_map_find_first((IntType)layerKfsMap);
		while (!is_undefined(lkey))
		{
			IntType layerId = (IntType)string_get_real(lkey);
			VarType kfmap = DsMap(layerKfsMap).Value(lkey);
			if (ds_map_valid(kfmap))
			{
				IntType listId = ds_list_create();
				std::vector<std::pair<RealType, IntType>> sorted;
				VarType pkey = ds_map_find_first((IntType)kfmap);
				while (!is_undefined(pkey))
				{
					withOne (obj_keyframe, (new obj_keyframe)->id, tlId)
					{
						self->position = string_get_real(pkey);
						self->loaded = true;
						self->timeline = tlId;
						self->selected = false;
						self->sound_play_index = null_;
						for (IntType v = 0; v < e_value_amount; v++)
							self->value[v] = tlObj->value_default.Value(v);
						project_load_values(DsMap(kfmap).Value(pkey), VarType::CreateRef(self->value));
						project_load_values_update(self);
						sorted.push_back({ self->position, self->id });
					}
					pkey = ds_map_find_next((IntType)kfmap, pkey);
				}
				std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
				for (const auto& entry : sorted)
					ds_list_add({ listId, entry.second });
				st.tlLists[tlId][layerId] = listId;
			}
			lkey = ds_map_find_next((IntType)layerKfsMap, lkey);
		}
	}

	void anim_layers_finish_load(ScopeAny self)
	{
		AnimLayersState& st = GetState();
		if (st.layers.size() <= 1 && !anim_layers_has_active_stack())
			return;
		IntType target = std::clamp((int)st.pendingLoadActive, 0, (int)st.layers.size() - 1);
		st.pendingLoadActive = 0;
		if (target != st.activeIndex)
			SwapTimelinesToLayer(target, true);
		RefreshAllTimelines(self);
	}

	// =========================================================================
	// Timeline UI Controls & Docked Animation Layers Stack Panel
	// =========================================================================
	void action_anim_layer_rename(ScopeAny self, VarType text)
	{
		(void)self;
		AnimLayersState& st = GetState();
		if (st.renamingLayerId < 0)
			return;
		for (AnimLayer& l : st.layers)
		{
			if (l.id == st.renamingLayerId)
			{
				QString clean = text.Str().QStr().trimmed();
				if (!clean.isEmpty())
					l.name = StringType(clean);
				break;
			}
		}
	}

	RealType anim_layers_get_panel_width(RealType contentWidth)
	{
		AnimLayersState& st = GetState();
		if (!st.panelExpanded || contentWidth < 360.0)
			return 0.0;
		const RealType maxW = std::max(140.0, (double)contentWidth - 160.0);
		return std::floor(std::clamp((double)st.panelWidth, 140.0, (double)maxW));
	}

	void anim_layers_menu_draw(ScopeAny self)
	{
		AnimLayersState& st = GetState();
		const RealType boxX = sVar(content_x);
		const RealType boxY = sVar(content_y);
		const RealType boxW = sVar(content_width);
		const RealType boxH = sVar(content_height);
		const RealType mx = gmlGlobal::mouse_x;
		const RealType my = gmlGlobal::mouse_y;

		const BoolType canResize = (sStr(settings_menu_ani_type) == /*""*/ STR(0)) && boxW > 40.0 && boxH > 40.0;
		BoolType nearL = false, nearR = false, nearT = false, nearB = false;
		if (canResize)
		{
			const BoolType inY = (my >= boxY - 6.0 && my <= boxY + boxH + 6.0);
			const BoolType inX = (mx >= boxX - 6.0 && mx <= boxX + boxW + 6.0);
			nearL = inY && (mx >= boxX - 6.0 && mx <= boxX + 5.0);
			nearR = inY && (mx >= boxX + boxW - 5.0 && mx <= boxX + boxW + 6.0);
			nearT = inX && (my >= boxY - 6.0 && my <= boxY + 5.0);
			nearB = inX && (my >= boxY + boxH - 5.0 && my <= boxY + boxH + 6.0);
			if (st.menuResizeMask == 0 && (nearL || nearR || nearT || nearB) && sBool(mouse_left_pressed))
			{
				st.menuResizeMask = (nearL ? 1 : 0) | (nearR ? 2 : 0) | (nearT ? 4 : 0) | (nearB ? 8 : 0);
				st.menuDragStartMX = mx;
				st.menuDragStartMY = my;
				st.menuDragStartW = boxW;
				st.menuDragStartH = (st.menuHeightOverride > 0.0) ? st.menuHeightOverride : boxH;
				st.menuDragStartX = sVar(settings_menu_x);
				st.menuDragStartY = sVar(settings_menu_y);
			}
		}

		if (st.menuResizeMask != 0)
		{
			if (sBool(mouse_left))
			{
				const RealType dmx = mx - st.menuDragStartMX;
				const RealType dmy = my - st.menuDragStartMY;
				const RealType maxWinH = std::max(240.0, (double)sReal(window_height) - 40.0);

				if (st.menuResizeMask & 2)
					st.menuWidth = std::clamp((double)(st.menuDragStartW + dmx), 180.0, 640.0);
				else if (st.menuResizeMask & 1)
				{
					const RealType nw = std::clamp((double)(st.menuDragStartW - dmx), 180.0, 640.0);
					const RealType grow = nw - st.menuDragStartW;
					st.menuWidth = nw;
					sVar(settings_menu_x) = std::max(4.0, (double)(st.menuDragStartX - grow));
				}

				if (st.menuResizeMask & 8)
				{
					const RealType nh = std::clamp((double)(st.menuDragStartH + dmy), 110.0, maxWinH);
					const RealType grow = nh - st.menuDragStartH;
					st.menuHeightOverride = nh;
					if (sBool(settings_menu_above))
						sVar(settings_menu_y) = std::min((double)sReal(window_height) - 4.0, (double)(st.menuDragStartY + grow));
				}
				else if (st.menuResizeMask & 4)
				{
					const RealType nh = std::clamp((double)(st.menuDragStartH - dmy), 110.0, maxWinH);
					const RealType grow = nh - st.menuDragStartH;
					st.menuHeightOverride = nh;
					if (!sBool(settings_menu_above))
						sVar(settings_menu_y) = std::max(4.0, (double)(st.menuDragStartY - grow));
				}
			}
			else
			{
				st.menuResizeMask = 0;
				st.menuJustFinishedResize = true;
			}
		}

		const IntType activeEdgeMask = (st.menuResizeMask != 0) ? st.menuResizeMask : ((nearL ? 1 : 0) | (nearR ? 2 : 0) | (nearT ? 4 : 0) | (nearB ? 8 : 0));
		if (activeEdgeMask != 0)
		{
			const bool hasL = (activeEdgeMask & 1) != 0, hasR = (activeEdgeMask & 2) != 0;
			const bool hasT = (activeEdgeMask & 4) != 0, hasB = (activeEdgeMask & 8) != 0;
			if ((hasL && hasT) || (hasR && hasB))
				sInt(mouse_cursor) = cr_size_nwse;
			else if ((hasR && hasT) || (hasL && hasB))
				sInt(mouse_cursor) = cr_size_nesw;
			else if (hasL || hasR)
				sInt(mouse_cursor) = cr_size_we;
			else
				sInt(mouse_cursor) = cr_size_ns;

			const RealType hiAlpha = (st.menuResizeMask != 0) ? 0.9 : 0.55;
			if (hasL) draw_box(boxX, boxY, 2.0, boxH, false, global::c_accent, hiAlpha);
			if (hasR) draw_box(boxX + boxW - 2.0, boxY, 2.0, boxH, false, global::c_accent, hiAlpha);
			if (hasT) draw_box(boxX, boxY, boxW, 2.0, false, global::c_accent, hiAlpha);
			if (hasB) draw_box(boxX, boxY + boxH - 2.0, boxW, 2.0, false, global::c_accent, hiAlpha);
		}

		const RealType rowW = std::max(156.0, st.menuWidth - 24.0);
		RealType y = sVar(dy);

		draw_set_font(sInt(font_caption));
		draw_label(self, { text_get({ StringType("animlayersmenuheader") }), sVar(dx), y + 7.0, fa_left, fa_middle, global::c_text_secondary, global::a_text_secondary, sInt(font_caption) });
		y += 18.0;
		draw_divide(sVar(dx), y, rowW);
		y += 4.0;

		const RealType listTopY = y;
		const RealType rowH = 25.0;
		const RealType totalListH = (RealType)st.layers.size() * rowH;
		const BoolType useFixedH = (st.menuHeightOverride > 0.0);
		const RealType footerAreaH = 42.0;
		const RealType maxListH = useFixedH ? std::max(28.0, (double)(st.menuHeightOverride - (listTopY - boxY) - footerAreaH - 4.0)) : totalListH;
		const RealType viewListH = useFixedH ? maxListH : totalListH;
		const RealType maxMenuScroll = useFixedH ? std::max(0.0, (double)(totalListH - viewListH)) : 0.0;
		st.menuScrollY = std::clamp((double)st.menuScrollY, 0.0, (double)maxMenuScroll);
		if (useFixedH && maxMenuScroll > 0.0 && app_mouse_box(self, sVar(dx), listTopY, rowW, viewListH) && sReal(mouse_wheel) != IntType(0))
			st.menuScrollY = std::clamp((double)st.menuScrollY + (double)sReal(mouse_wheel) * 25.0, 0.0, (double)maxMenuScroll);

		if (useFixedH)
			clip_begin(sVar(dx) - 2.0, listTopY, rowW + 4.0, viewListH);

		// Stack layers top-to-bottom (highest index first, Base at bottom)
		RealType rowY = listTopY - (useFixedH ? st.menuScrollY : 0.0);
		for (int idx = st.layers.size() - 1; idx >= 0; idx--)
		{
			if (useFixedH && (rowY + 24.0 <= listTopY || rowY >= listTopY + viewListH))
			{
				rowY += rowH;
				continue;
			}
			const AnimLayer& l = st.layers[idx];
			const BoolType isAct = (idx == st.activeIndex);
			const BoolType inClip = !useFixedH || (my >= listTopY && my <= listTopY + viewListH);
			const BoolType hover = (activeEdgeMask == 0) && inClip && app_mouse_box(self, sVar(dx), rowY, rowW, 24.0);
			if (isAct)
				draw_box(sVar(dx), rowY, rowW, 24.0, false, global::c_accent_overlay, global::a_accent_overlay);
			else if (hover)
				draw_box(sVar(dx), rowY, rowW, 24.0, false, global::c_hover, global::a_hover);

			IntType col = isAct ? global::c_accent : (l.muted ? global::c_text_tertiary : global::c_text_main);
			RealType alpha = isAct ? global::a_accent : (l.muted ? global::a_text_tertiary : global::a_text_main);

			draw_set_font(sInt(font_value));
			QString rightStatus;
			if (l.muted) rightStatus += "Hidden";
			if (l.locked) rightStatus += (rightStatus.isEmpty() ? "[L]" : " [L]");
			RealType nameLimitW = rightStatus.isEmpty() ? (rowW - 14.0) : (rowW - 64.0);
			draw_label(self, { string_limit(l.name, nameLimitW), sVar(dx) + 6.0, rowY + 12.0, fa_left, fa_middle, col, alpha, sInt(font_value) });
			if (!rightStatus.isEmpty())
			{
				draw_set_font(sInt(font_caption));
				draw_label(self, { StringType(rightStatus), sVar(dx) + rowW - 6.0, rowY + 12.0, fa_right, fa_middle, global::c_text_secondary, global::a_text_secondary, sInt(font_caption) });
			}

			if (hover)
			{
				sInt(mouse_cursor) = cr_handpoint;
				if (sBool(mouse_left_released))
				{
					anim_layers_set_active(self, idx);
					sStr(settings_menu_ani_type) = /*"hide"*/ STR(844);
				}
			}
			rowY += rowH;
		}
		if (useFixedH)
			clip_end();

		y = listTopY + (useFixedH ? std::min(totalListH, viewListH) : totalListH);
		if (useFixedH && (boxY + st.menuHeightOverride - footerAreaH - 4.0) > y)
			y = boxY + st.menuHeightOverride - footerAreaH - 4.0;

		y += 3.0;
		draw_divide(sVar(dx), y, rowW);
		y += 5.0;

		if (activeEdgeMask == 0 && draw_button_label(self, StringType("animlayersaddshort"), sVar(dx), y, rowW, icons_PLUS, e_button_SECONDARY))
		{
			anim_layers_add(self, e_anim_layer_ADDITIVE);
			sStr(settings_menu_ani_type) = /*"hide"*/ STR(844);
		}
		y += 34.0;

		// Subtle bottom-right corner grip visual hint
		if (boxW > 40.0 && boxH > 40.0)
		{
			draw_box(boxX + boxW - 7.0, boxY + boxH - 3.0, 4.0, 1.0, false, global::c_text_tertiary, 0.55);
			draw_box(boxX + boxW - 3.0, boxY + boxH - 7.0, 1.0, 4.0, false, global::c_text_tertiary, 0.55);
		}

		if (useFixedH)
			y = std::max(y, boxY + st.menuHeightOverride - 4.0);

		sVar(dy) = y;
		sVar(settings_menu_w) = rowW + 24.0;
	}

	RealType anim_layers_draw_header_controls(ScopeAny self, RealType x, RealType y, RealType h, RealType maxW)
	{
		AnimLayersState& st = GetState();
		if (maxW < 28.0)
			return 0.0;

		const RealType btnH = 24.0;
		const RealType by = y + std::floor((h - btnH) * 0.5);
		RealType cx = x;

		// Collapsible Layers panel toggle button
		if (draw_button_icon(self, { StringType("timelineanimlayerspanel"), cx, by, 24.0, btnH, st.panelExpanded, icons_VIEW_LIST, null_, false, StringType("tooltiptllayerspanel") }))
			st.panelExpanded = !st.panelExpanded;
		cx += 26.0;

		if (maxW >= 96.0)
		{
			// Compact Active Layer selector pill
			const RealType pillW = std::clamp((double)(maxW - 30.0), 66.0, 124.0);
			const AnimLayer& act = st.layers[std::clamp((int)st.activeIndex, 0, (int)st.layers.size() - 1)];
			const BoolType menuOpen = (sStr(settings_menu_name) == StringType("timelineanimlayers") && sStr(settings_menu_ani_type) != /*"hide"*/ STR(844));
			const BoolType hover = app_mouse_box(self, cx, by, pillW, btnH) && !sBool(popup_mouseon) && !sBool(toast_mouseon) && !sBool(context_menu_mouseon);

			IntType bgCol = (st.layers.size() > 1 || menuOpen) ? global::c_accent_overlay : global::c_level_bottom;
			RealType bgAlpha = (st.layers.size() > 1 || menuOpen) ? global::a_accent_overlay : 0.7;
			draw_box(cx, by, pillW, btnH, false, bgCol, bgAlpha);
			if (hover)
				draw_box(cx, by, pillW, btnH, false, global::c_hover, global::a_hover);
			draw_box(cx, by, pillW, btnH, true, (st.layers.size() > 1 || menuOpen) ? global::c_accent : global::c_border, 1.0);

			QString disp = act.name.QStr();
			if (st.layers.size() > 1)
				disp += QString(" (%1)").arg(st.layers.size());
			if (act.locked)
				disp = "[L] " + disp;

			draw_set_font(sInt(font_caption));
			draw_label(self, { string_limit(StringType(disp), pillW - 18.0), cx + 6.0, by + 12.0, fa_left, fa_middle,
				(st.layers.size() > 1) ? global::c_accent : global::c_text_main,
				(st.layers.size() > 1) ? global::a_accent : global::a_text_main, sInt(font_caption) });
			draw_image({ ID_spr_icons, icons_CHEVRON_DOWN_TINY, cx + pillW - 9.0, by + 12.0, 1.0, 1.0, global::c_text_secondary, global::a_text_secondary });

			tip_set(self, text_get({ StringType("tooltiptllayersmenu") }), cx, by, pillW, btnH, true);

			if (hover)
			{
				sInt(mouse_cursor) = cr_handpoint;
				if (sBool(mouse_left_pressed))
				{
					menu_settings_set(self, cx, by, StringType("timelineanimlayers"), btnH);
					sInt(settings_menu_script) = kScriptIdAnimLayerMenuDraw;
					sVar(settings_menu_w) = st.menuWidth;
				}
			}

			cx += pillW + 4.0;
		}
		else
		{
			cx += 2.0;
		}
		return (cx - x);
	}

	void anim_layers_draw_panel(ScopeAny self, RealType x, RealType y, RealType w, RealType h)
	{
		if (w <= 10.0 || h <= 20.0)
			return;

		AnimLayersState& st = GetState();
		if (st.renameTbx <= 0)
			st.renameTbx = new_textbox(true, 48, /*""*/ STR(0));

		// Right-edge splitter dragging to resize docked Layers panel width
		const BoolType onRightEdge = (gmlGlobal::mouse_x >= x + w - 5.0 && gmlGlobal::mouse_x <= x + w + 5.0 && gmlGlobal::mouse_y >= y && gmlGlobal::mouse_y <= y + h)
			&& !sBool(popup_mouseon) && !sBool(toast_mouseon) && !sBool(context_menu_mouseon);
		if ((onRightEdge || st.panelResizing))
		{
			sInt(mouse_cursor) = cr_size_we;
			if (!st.panelResizing && sBool(mouse_left_pressed))
			{
				st.panelResizing = true;
				st.panelResizeOffsetX = gmlGlobal::mouse_x - (x + w);
			}
		}
		if (st.panelResizing)
		{
			if (sBool(mouse_left))
				st.panelWidth = std::max(140.0, (double)(gmlGlobal::mouse_x - st.panelResizeOffsetX - x));
			else
				st.panelResizing = false;
		}

		// Background & right separator divider
		draw_box(x, y, w, h, false, global::c_level_middle, 1.0);
		if (onRightEdge || st.panelResizing)
			draw_box(x + w - 2.0, y, 2.0, h, false, global::c_accent, st.panelResizing ? 0.9 : 0.55);
		else
			draw_divide_vertical(x + w - 1.0, y, h);
		draw_divide(x, y, w);

		// Panel header bar (32px matches timeline search/time bar)
		const RealType barH = 32.0;
		draw_box(x, y, w - 1.0, barH, false, global::c_level_bottom, 0.6);
		draw_divide(x, y + barH, w - 1.0);

		draw_set_font(sInt(font_value));
		draw_label(self, { text_get({ StringType("animlayerspaneltitle") }), x + 8.0, y + 16.0, fa_left, fa_middle, global::c_text_main, global::a_text_main, sInt(font_value) });

		// Add layer button in header
		RealType btnX = x + w - 28.0;
		if (draw_button_icon(self, { StringType("animlayerspaneladd"), btnX, y + 4.0, 24.0, 24.0, false, icons_PLUS, null_, false, StringType("tooltiptllayeradd") }))
			anim_layers_add(self, e_anim_layer_ADDITIVE);

		// Stack body area
		const RealType footerH = 22.0;
		const RealType bodyY = y + barH + 1.0;
		const RealType bodyH = std::max(24.0, h - barH - footerH - 1.0);
		const RealType rowH = 28.0;
		const RealType totalContentH = (RealType)st.layers.size() * rowH;
		const RealType maxScroll = std::max(0.0, totalContentH - bodyH);
		st.panelScrollY = std::clamp((double)st.panelScrollY, 0.0, (double)maxScroll);

		if (app_mouse_box(self, x, bodyY, w, bodyH) && sReal(mouse_wheel) != IntType(0) && maxScroll > 0.0)
			st.panelScrollY = std::clamp((double)st.panelScrollY + (double)sReal(mouse_wheel) * 24.0, 0.0, (double)maxScroll);

		IntType pendingActivate = -1;
		IntType pendingDelete = -1;
		IntType pendingMergeDown = -1;

		// Render layer rows top-to-bottom (top layer down to Base at index 0)
		clip_begin(x, bodyY, w - 1.0, bodyH);
		RealType curY = bodyY - st.panelScrollY;
		for (int idx = st.layers.size() - 1; idx >= 0; idx--)
		{
			if (curY + rowH <= bodyY || curY >= bodyY + bodyH)
			{
				curY += rowH;
				continue;
			}

			AnimLayer& layer = st.layers[idx];
			const BoolType isAct = (idx == st.activeIndex);
			const BoolType isBase = (idx == 0);
			const BoolType rowHover = !onRightEdge && !st.panelResizing
				&& app_mouse_box(self, x, std::max(bodyY, curY), w - 5.0, std::min(bodyY + bodyH, curY + rowH) - std::max(bodyY, curY))
				&& !sBool(popup_mouseon) && !sBool(toast_mouseon) && !sBool(context_menu_mouseon);

			if (isAct)
				draw_box(x, curY, w - 1.0, rowH, false, global::c_accent_overlay, global::a_accent_overlay);
			else if (rowHover)
				draw_box(x, curY, w - 1.0, rowH, false, global::c_hover, global::a_hover);

			if (isAct)
				draw_box(x, curY, 3.0, rowH, false, global::c_accent, 1.0);
			draw_divide(x, curY + rowH - 1.0, w - 1.0);

			BoolType consumedClick = false;
			const RealType iconY = curY + 6.0;
			RealType rx = x + w - 22.0;

			// Delete & Merge Down for non-Base layers on hover or active row
			if (!isBase && (rowHover || isAct))
			{
				if (draw_button_icon(self, { StringType("animlayerdel_") + string(layer.id), rx, iconY, 16.0, 16.0, false, icons_DELETE, null_, false, StringType("tooltiptllayerdelete") }))
				{
					pendingDelete = idx;
					consumedClick = true;
				}
				if (app_mouse_box(self, rx, iconY, 16.0, 16.0)) consumedClick = true;
				rx -= 18.0;

				if (draw_button_icon(self, { StringType("animlayermerge_") + string(layer.id), rx, iconY, 16.0, 16.0, false, icons_MERGE, null_, false, StringType("tooltiptllayermerge") }))
				{
					pendingMergeDown = idx;
					consumedClick = true;
				}
				if (app_mouse_box(self, rx, iconY, 16.0, 16.0)) consumedClick = true;
				rx -= 18.0;
			}

			// Lock button
			if (draw_button_icon(self, { StringType("animlayerlock_") + string(layer.id), rx, iconY, 16.0, 16.0, layer.locked, layer.locked ? icons_LOCK_SMALL : icons_UNLOCK_SMALL, null_, false, StringType("tooltiptllayerlock") }))
			{
				const AnimLayersSnapshot beforeSnap = CaptureSnapshot();
				layer.locked = !layer.locked;
				PushLayerHistory(beforeSnap);
				consumedClick = true;
			}
			if (app_mouse_box(self, rx, iconY, 16.0, 16.0)) consumedClick = true;
			rx -= 18.0;

			// Mute / Visible eye button
			if (draw_button_icon(self, { StringType("animlayermute_") + string(layer.id), rx, iconY, 16.0, 16.0, layer.muted, layer.muted ? icons_HIDDEN_SMALL : icons_VISIBLE_SMALL, null_, false, StringType("tooltiptllayermute") }))
			{
				const AnimLayersSnapshot beforeSnap = CaptureSnapshot();
				layer.muted = !layer.muted;
				RefreshAllTimelines(self);
				PushLayerHistory(beforeSnap);
				consumedClick = true;
			}
			if (app_mouse_box(self, rx, iconY, 16.0, 16.0)) consumedClick = true;

			// Layer Name (or active inline rename textbox)
			const RealType nameX = x + 8.0;
			const RealType nameMaxW = std::max(28.0, (double)(rx - nameX - 4.0));
			if (st.renamingLayerId == layer.id)
			{
				draw_box(nameX - 2.0, iconY, nameMaxW + 4.0, 16.0, false, global::c_level_bottom, 1.0);
				draw_box(nameX - 2.0, iconY, nameMaxW + 4.0, 16.0, true, global::c_accent, 1.0);
				draw_set_font(sInt(font_value));
				if (textbox_draw(self, st.renameTbx, nameX, iconY + 1.0, nameMaxW, 14.0, true))
					action_anim_layer_rename(self, ObjType(obj_textbox, st.renameTbx)->text);
				consumedClick = true;
				if (sVar(window_focus) != string(st.renameTbx))
				{
					action_anim_layer_rename(self, ObjType(obj_textbox, st.renameTbx)->text);
					if (layer.name != st.renameOldName)
					{
						StringType newName = layer.name;
						layer.name = st.renameOldName;
						const AnimLayersSnapshot beforeSnap = CaptureSnapshot();
						layer.name = newName;
						PushLayerHistory(beforeSnap);
					}
					if (sVar(window_busy) == string(st.renameTbx))
						sVar(window_busy) = /*""*/ STR(0);
					st.renamingLayerId = -1;
				}
			}
			else
			{
				draw_set_font(sInt(font_value));
				draw_label(self, { string_limit(layer.name, nameMaxW), nameX, curY + rowH * 0.5, fa_left, fa_middle,
					isAct ? global::c_accent : (layer.muted ? global::c_text_tertiary : global::c_text_main),
					layer.muted ? 0.65 : 1.0, sInt(font_value) });
			}

			// Row click activates layer; double-click on name starts inline rename
			if (rowHover && !consumedClick)
			{
				sInt(mouse_cursor) = cr_handpoint;
				if (sBool(mouse_left_double_pressed) && app_mouse_box(self, nameX, curY, nameMaxW, rowH))
				{
					st.renamingLayerId = layer.id;
					st.renameOldName = layer.name;
					ObjType(obj_textbox, st.renameTbx)->text = layer.name;
					sVar(window_busy) = string(st.renameTbx);
					sVar(window_focus) = sVar(window_busy);
				}
				else if (sBool(mouse_left_pressed) && !isAct)
				{
					pendingActivate = idx;
				}
			}

			curY += rowH;
		}
		clip_end();

		// Execute deferred list mutations safely outside iteration
		if (pendingActivate >= 0)
			anim_layers_set_active(self, pendingActivate);
		else if (pendingDelete >= 0)
			anim_layers_delete(self, pendingDelete);
		else if (pendingMergeDown >= 0)
			anim_layers_merge_down(self, pendingMergeDown);

		// Footer status bar
		const RealType footY = y + h - footerH;
		draw_box(x, footY, w - 1.0, footerH, false, global::c_level_bottom, 0.7);
		draw_divide(x, footY, w - 1.0);
		const AnimLayer& actNow = st.layers[std::clamp((int)st.activeIndex, 0, (int)st.layers.size() - 1)];
		QString footText = actNow.locked
			? QString("Locked: %1").arg(actNow.name.QStr())
			: QString("Active: %1").arg(actNow.name.QStr());
		draw_set_font(sInt(font_caption));
		draw_label(self, { string_limit(StringType(footText), w - 16.0), x + 8.0, footY + 11.0, fa_left, fa_middle,
			actNow.locked ? global::c_accent : global::c_text_secondary, 1.0, sInt(font_caption) });
	}
}
