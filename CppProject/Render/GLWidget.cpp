#if API_OPENGL
#include "GLWidget.hpp"

#include "AppHandler.hpp"
#include "Asset/Shader.hpp"
#include "Asset/Surface.hpp"
#include "Generated/Scripts.hpp"
#include "GraphicsApiHandler.hpp"
#include "PrimitiveRenderer.hpp"
#include "TexturePage.hpp"
#include "VertexBufferRenderer.hpp"

#include <QDesktopWidget>

namespace CppProject
{
	void GLWidget::initializeGL()
	{
		GFX->Init();

		// Create VAO to enable OpenGL Core
		GFX->glGenVertexArrays(1, &glVboId);
		GL_CHECK_ERROR();

		// Create swapchain
		swapchain[0] = new Surface;
		swapchain[1] = new Surface;

		QWidget::setAttribute(Qt::WA_TransparentForMouseEvents);
	}

	void GLWidget::resizeGL(int width, int height)
	{
		QWidget::update();
	}

	void GLWidget::paintGL()
	{
		if (!widgetRender)
			return;
		
		const RealType dpr = std::max(1.0, (RealType)this->devicePixelRatioF());
		GFX->glViewport(0, 0, (GLsizei)std::llround(width() * dpr), (GLsizei)std::llround(height() * dpr));
		GL_CHECK_ERROR();

		GFX->surface = swapchain[presentIndex];
		swapPending = false;
 
		if (!App->blocked)
		{
			GFX->shader = PR->GetShader();
			GFX->shader->BeginUse();
		}

		GFX->SetCulling(false);
		GFX->SetDepthTest(false);
		GFX->glDisable(GL_SCISSOR_TEST);
		GFX->glDisable(GL_BLEND);

		// Render swapchain surface as opaque RGB (alpha = 1.0) so anti-aliased text and
		// semi-transparent UI overlays never punch alpha holes into Qt/Wayland composition.
		// GFX->surface is already sized to the logical scaled dimensions and PrimitiveRenderer
		// projects with GFX->surface->ortho, so drawing at 1.0x fills the full viewport cleanly.
		draw_clear_alpha(0, 1.0);
		GFX->glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
		const bool fractionalScale = std::abs(App->scale - std::round(App->scale)) > 0.001;
		gpu_set_texfilter(fractionalScale);
		draw_surface_ext(GFX->surface->id, 0, 0, 1.0, 1.0, 0.0, -1, 1.0);
		GFX->SubmitBatch();
		GFX->glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

		GFX->SetCulling(true);
		GFX->glEnable(GL_BLEND);

		if (!App->blocked)
			GFX->shader->EndUse();

		GFX->glFlush();
	}
}
#endif