#pragma once

#include "Common.hpp"

class QWidget;

namespace CppProject
{
	namespace WaylandSupport
	{
		// Configure QT_QPA_PLATFORM before QApplication construction (native Wayland with xcb fallback)
		void ConfigurePlatformEnv();

		// Returns true when running on Qt's native Wayland platform plugin
		bool IsWaylandSession();

		// Returns Qt's underlying wl_display* (or nullptr if unavailable / not Wayland)
		void* GetDisplay();

		// Returns Qt's underlying wl_surface* for a widget's native window (or nullptr)
		void* GetSurface(QWidget* widget);

		// Lock pointer to the widget's Wayland surface and stream relative motion deltas
		bool LockPointer(QWidget* widget);

		// Release active Wayland pointer lock (optionally setting compositor cursor position hint in logical surface coords)
		void UnlockPointer(QWidget* widget = nullptr, double hintX = -1.0, double hintY = -1.0);

		// Returns true while Wayland pointer lock is currently active for widget
		bool IsPointerLocked(QWidget* widget = nullptr);

		// Consumes accumulated relative pointer delta (in logical surface pixels) since last call
		bool ConsumeRelativeDelta(double& outDx, double& outDy);

		// Clean up Wayland protocol objects before QApplication shutdown
		void Shutdown();
	}
}
