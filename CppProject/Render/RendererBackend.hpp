#pragma once

#include "Common.hpp"
#include "Type/VarType.hpp"
#include "Asset/Scope.hpp"

namespace CppProject
{
	enum GraphicsBackend : IntType
	{
		e_gfx_OPENGL = 0,
		e_gfx_DIRECTX11 = 1,
		e_gfx_VULKAN = 2
	};

	// Startup probe & preference management
	void renderer_backend_init_startup(const QString& userDir);
	IntType renderer_backend_default();
	IntType renderer_backend_get_preferred();
	void renderer_backend_set_preferred(IntType backend);
	IntType renderer_backend_get_active();
	void renderer_backend_set_active(IntType backend);
	BoolType renderer_backend_wants_vulkan();
	BoolType renderer_backend_is_vulkan_active();

	// Serialization helpers
	StringType renderer_backend_name(IntType backend);
	IntType renderer_backend_from_name(const StringType& name);

	// Hardware capability & UI status
	BoolType renderer_backend_is_vulkan_hw_available();
	StringType renderer_backend_get_status_text();
	void action_setting_graphics_backend(ScopeAny self, VarType val);
}

#define VK_ACTIVE (CppProject::renderer_backend_is_vulkan_active())
