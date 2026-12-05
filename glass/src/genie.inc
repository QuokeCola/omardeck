// The genie: a window poured into its dock icon as it is minimized, and back out
// as it is restored. Part of main.cpp (included there).
//
// Hyprland draws a window that has a "transformer" on a buffer of its own first,
// decorations and all, hands that buffer to the transformer, and draws what it
// gives back, with the blur behind following the same shape. So this bends the
// window itself, live and at its own pixels, and there is no picture of it to
// swap in and out.
//
// Since Hyprland 0.57 that buffer is no longer the size of the monitor: it is
// cut to the window, and the transformer says how much room what it gives back
// needs (transformedExtents). Here that is the whole monitor, as it was before.
//
//   hyprctl genie out <address> <sinkLeft> <sinkRight> <sinkY> <ms>
//       pour the window into the icon; when it is in, the event
//       `genie>>out,<address>` says so and the window stays unseen until it is
//       moved off its workspace (or a second and a half has passed).
//   hyprctl genie in <address> <sinkLeft> <sinkRight> <sinkY> <ms>
//       arm a window that is about to be put back: unseen until Hyprland first
//       draws it, then poured out of the icon.
//   hyprctl genie cancel <address>
// The sink is in logical pixels from the monitor's top left corner.

#include <hyprland/src/render/transformer/Transformer.hpp>
#include <hyprland/src/render/transformer/TransformerList.hpp>
#include <hyprland/src/render/Framebuffer.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include <hyprland/src/output/MonitorResources.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
// The first place this is included, so buttons.inc's way in to the list of
// decorations is opened here (see there).
#define private public
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#undef private
#include <hyprland/src/desktop/view/window/WindowEffectsController.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/animation/WorkspaceAnimationController.hpp>

#include <sstream>
#include <vector>

static uint64_t g_rerouted = 0;

namespace Genie {

    static const char* FRAG =
#include "genie.frag.inc"
        ;

    static const char* LENS_FRAG =
#include "lens.frag.inc"
        ;

    static SP<CShader> g_shader;
    static bool        g_shaderFailed = false;
    static SP<CShader> g_lensShader;
    static bool        g_lensFailed = false;
    static struct {
        GLint win, sink, sinkY, bend, slide, flipY, surf, monPx, radius, bezel, refraction, dispersion, specular, lightDir, brightness, saturation;
    } g_lensLoc;

    static std::string g_lensWhy;

    static bool ensureLensShader() {
        if (g_lensShader)
            return true;
        if (g_lensFailed)
            return false;
        auto shader = makeShared<CShader>();
        if (!shader->createProgram(VERT_PLAIN, LENS_FRAG, true)) {
            g_lensFailed = true;
            return false;
        }
        const GLuint prog = shader->program();
        auto         loc  = [prog](const char* n) { return glGetUniformLocation(prog, n); };
        g_lensLoc         = {loc("win"),   loc("sink"),       loc("sinkY"),      loc("bend"),     loc("slide"),    loc("flipY"),      loc("surf"),      loc("monPx"),
                             loc("radius"), loc("bezel"),     loc("refraction"), loc("dispersion"), loc("specular"), loc("lightDir"), loc("brightness"), loc("saturation")};
        g_lensShader      = shader;
        return true;
    }
    static struct {
        GLint win, sink, sinkY, bend, slide, flipY, outRect, inRect;
    } g_loc;

    static bool ensureShader() {
        if (g_shader)
            return true;
        if (g_shaderFailed)
            return false;
        auto shader = makeShared<CShader>();
        if (!shader->createProgram(VERT_PLAIN, FRAG, true)) {
            g_shaderFailed = true;
            return false;
        }
        const GLuint prog = shader->program();
        auto         loc  = [prog](const char* n) { return glGetUniformLocation(prog, n); };
        g_loc             = {loc("win"), loc("sink"), loc("sinkY"), loc("bend"), loc("slide"), loc("flipY"), loc("outRect"), loc("inRect")};
        g_shader          = shader;
        return true;
    }

    // y of a cubic bezier from (0,0) to (1,1) with control points (x1,y1) (x2,y2), at x.
    static float bezier(float x1, float y1, float x2, float y2, float x) {
        auto  at = [](float a, float b, float t) { return 3.F * a * (1.F - t) * (1.F - t) * t + 3.F * b * (1.F - t) * t * t + t * t * t; };
        float lo = 0.F, hi = 1.F, t = x;
        for (int i = 0; i < 24; i++) {
            t = (lo + hi) / 2.F;
            (at(x1, x2, t) < x ? lo : hi) = t;
        }
        return at(y1, y2, t);
    }

    // A stencil for the buffer a poured window is drawn to.
    //
    // Hyprland 0.57 draws a window that has a transformer to a buffer its own
    // size, and those buffers come without the stencil the monitor's have.
    // Omarchy's titlebar is drawn taller than it is, down over the top of the
    // window, and relies on a stencil to cut the window out of it: without one
    // the rest of the bar shows as a dark band across the top of the window for
    // as long as it is poured. So the window's pass is given one for its
    // duration: the first of these puts it on, the second takes it off, since
    // the buffer goes back to a pool and comes out again at another size.
    static GLuint   g_stencilRB = 0;
    static Vector2D g_stencilSize;
    static GLint    g_stencilOn = 0; // the framebuffer wearing it

    class CStencilElement : public IPassElement {
      public:
        bool attach;
        CStencilElement(bool attach_) : attach(attach_) {}

        virtual std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) {
            GLint fb = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
            if (!attach) {
                if (g_stencilOn && fb == g_stencilOn)
                    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
                g_stencilOn = 0;
                return {};
            }
            const auto FB  = ctx.m_data.currentFB;
            const auto TEX = FB ? FB->getTexture() : nullptr;
            if (!fb || !TEX || FB->getStencilTex() || TEX->m_size.x < 1 || TEX->m_size.y < 1)
                return {};
            GLint has = GL_NONE;
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &has);
            if (has != GL_NONE)
                return {};
            GLint before = 0;
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &before);
            if (!g_stencilRB)
                glGenRenderbuffers(1, &g_stencilRB);
            glBindRenderbuffer(GL_RENDERBUFFER, g_stencilRB);
            if (g_stencilSize != TEX->m_size) {
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, TEX->m_size.x, TEX->m_size.y);
                g_stencilSize = TEX->m_size;
            }
            glBindRenderbuffer(GL_RENDERBUFFER, before);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_stencilRB);
            if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
                return {};
            }
            g_stencilOn = fb;
            return {};
        }
        virtual bool needsLiveBlur(Render::CRenderContext&) {
            return false;
        }
        virtual bool needsPrecomputeBlur(Render::CRenderContext&) {
            return false;
        }
        virtual const char* passName() {
            return "omardeck-genie-stencil";
        }
        virtual ePassElementType type() {
            return EK_CUSTOM;
        }
        virtual bool undiscardable(Render::CRenderContext&) {
            return true;
        }
        virtual bool disableSimplification(Render::CRenderContext&) {
            return true;
        }
    };

    class CTransformer;
    static std::vector<CTransformer*> g_live;
    static SP<CEventLoopTimer>        g_tick;
    static void                       arm();

    class CTransformer : public Render::IWindowTransformer {
      public:
        PHLWINDOWREF                   window;
        bool                           out = true;
        float                          sinkL = 0, sinkR = 0, sinkY = 0; // logical, monitor-local
        float                          ms = 500;
        std::optional<Time::steady_tp> start;   // when the animation began
        Time::steady_tp                made = Time::steadyNow();
        std::optional<Time::steady_tp> landed;  // out: when the window was all in
        bool                           said = false;
        bool                           held = false; // in: the windows a maximized one hides are being kept on
        int                            call = 0; // transform() calls for this frame: the window, then its blur matte
        // The pour as last drawn, for the lens (lens() below): the window with its
        // shadow, 0..1 of the monitor, and how far along it is.
        struct {
            bool  valid = false;
            float win[4] = {0, 0, 0, 0};
            float bend = 0, slide = 0;
        } drawn;
        bool                           dead = false; // dropped: Hyprland's list only lets go of transformers that say they are not active

        CTransformer() {
            g_live.push_back(this);
        }
        virtual ~CTransformer() {
            std::erase(g_live, this);
        }

        // 0 the window in place .. 1 gone into the icon
        float p() const {
            if (!start)
                return out ? 0.F : 1.F;
            const float t = std::clamp(std::chrono::duration<float, std::milli>(Time::steadyNow() - *start).count() / std::max(ms, 1.F), 0.F, 1.F);
            // Out eases in: the window leaves slowly and is quickest as it goes into
            // the icon. In eases out: quick out of the icon, slow into place.
            return out ? bezier(0.8F, 0.F, 0.8F, 1.F, t) : 1.F - bezier(0.5F, 0.F, 0.2F, 1.F, t);
        }
        bool over() const {
            return start && std::chrono::duration<float, std::milli>(Time::steadyNow() - *start).count() >= ms;
        }

        // Decorations that miss the window's own buffer.
        //
        // While the window is drawn to its buffer, Hyprland sends what is drawn to
        // that buffer's pass. A decoration that adds itself to the main pass by
        // name, as Omarchy's titlebar does, lands on the screen instead: the bar
        // stayed where it was while the window under it was poured away. So what
        // the main pass has gained between these two calls, which Hyprland makes
        // before and after the window's own drawing, is brought over.
        Render::CRenderPass* nested = nullptr;
        size_t               mainCount = 0;

        virtual void preWindowRender(CRenderContext& ctx, CSurfacePassElement::SRenderData*) {
            call      = 0;
            nested    = &g_pHyprRenderer->currentPass(ctx);
            mainCount = ctx.m_pass.m_passElements.size();
            if (nested == &ctx.m_pass)
                nested = nullptr;
        }

        virtual void amendTransformedRenderData(CRenderContext& ctx, const CBox&, SMotionBlurData*, const Render::SWindowRenderPresentation&) {
            auto& main = ctx.m_pass.m_passElements;
            if (nested && main.size() > mainCount) {
                for (size_t i = mainCount; i < main.size(); i++) {
                    nested->m_passElements.emplace_back(std::move(main[i]));
                    g_rerouted++;
                }
                main.erase(main.begin() + mainCount, main.end());
            }
            if (nested && !nested->m_passElements.empty()) {
                nested->m_passElements.insert(nested->m_passElements.begin(), Render::CRenderPass::SPassElementData{.element = makeUnique<CStencilElement>(true)});
                nested->m_passElements.emplace_back(Render::CRenderPass::SPassElementData{.element = makeUnique<CStencilElement>(false)});
            }
            nested = nullptr;
        }

        virtual bool active() const {
            return !dead;
        }

        // What comes back needs the room between the window and the icon: the
        // whole monitor, which is what the buffers were before 0.57. Boxes here
        // are logical and from the monitor's corner.
        virtual CBox transformedExtents(const CBox& currentBox) const {
            const auto PWINDOW  = window.lock();
            const auto PMONITOR = PWINDOW ? PWINDOW->m_monitor.lock() : nullptr;
            if (!PMONITOR || p() <= 0.F)
                return currentBox;
            const CBox   MON = {{}, PMONITOR->m_size};
            const double x1 = std::min(currentBox.x, MON.x), y1 = std::min(currentBox.y, MON.y);
            const double x2 = std::max(currentBox.x + currentBox.w, MON.x + MON.w), y2 = std::max(currentBox.y + currentBox.h, MON.y + MON.h);
            return {x1, y1, x2 - x1, y2 - y1};
        }

        // The same for what to repaint, where the box is in the layout's coordinates.
        virtual CBox transformBoxForDamage(const CBox& currentBox) const {
            const auto PWINDOW  = window.lock();
            const auto PMONITOR = PWINDOW ? PWINDOW->m_monitor.lock() : nullptr;
            if (!PMONITOR)
                return currentBox;
            return transformedExtents(currentBox.copy().translate(-PMONITOR->m_position)).translate(PMONITOR->m_position);
        }

        virtual Render::SWindowTransformBuffer transform(CRenderContext& ctx, const Render::SWindowTransformBuffer& in, const Render::SWindowTransformContext& context) {
            call++;
            const auto PWINDOW  = window.lock();
            const auto PMONITOR = context.monitor.lock();
            if (!PWINDOW || !PMONITOR || !in.framebuffer || !in.framebuffer->getTexture() || context.renderingSnapshot)
                return in;
            if (!start) {
                start = Time::steadyNow();
                arm();
            }
            const float P = p();
            drawn.valid   = false;
            if (P <= 0.F)
                return in; // in place: the window as drawn
            if (!ensureShader())
                return in;

            // The buffer to draw on covers context.outputBox, the one that came in
            // covers in.box: both in pixels from the monitor's corner, and neither
            // the size of the monitor any more.
            const float k      = PMONITOR->m_scale;
            const CBox  CANVAS = Render::pixelBoxForLogical(context.outputBox.copy().expand(1.0 / k), k);
            if (CANVAS.empty() || in.box.empty())
                return in;
            const auto OUT = g_pHyprRenderer->getWorkBuffer(ctx, CANVAS.size());
            if (!OUT || OUT == in.framebuffer)
                return in;

            const Vector2D px  = PMONITOR->m_transformedSize;
            CBox           box = context.currentBox;
            box.scale(k);
            const float b = std::clamp(P / 0.5F, 0.F, 1.F);

            auto        guard = g_pHyprRenderer->bindTempFB(ctx, OUT);
            auto*       gl    = g_pHyprOpenGL.get();
            gl->blend(false);
            gl->scissor(ctx, (const pixman_box32*)nullptr);
            gl->setViewport(0, 0, CANVAS.w, CANVAS.h);

            auto shader = gl->useShader(g_shader);
            gl->setActiveTexture(GL_TEXTURE0);
            auto tex = in.framebuffer->getTexture();
            tex->bind();
            tex->setTexParameter(GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            tex->setTexParameter(GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            tex->setTexParameter(GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            tex->setTexParameter(GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            shader->setUniformInt(SHADER_TEX, 0);
            glUniform4f(g_loc.win, box.x / px.x, box.y / px.y, (box.x + box.width) / px.x, (box.y + box.height) / px.y);
            drawn = {true, {(float)(box.x / px.x), (float)(box.y / px.y), (float)((box.x + box.width) / px.x), (float)((box.y + box.height) / px.y)},
                     b * b * (3.F - 2.F * b), std::clamp((P - 0.12F) / 0.88F, 0.F, 1.F)};
            glUniform2f(g_loc.sink, sinkL * k / px.x, sinkR * k / px.x);
            glUniform1f(g_loc.sinkY, sinkY * k / px.y);
            glUniform1f(g_loc.bend, b * b * (3.F - 2.F * b));
            glUniform1f(g_loc.slide, std::clamp((P - 0.12F) / 0.88F, 0.F, 1.F));
            glUniform1f(g_loc.flipY, g_cfg.genieFlip->value() ? 1.F : 0.F);
            glUniform4f(g_loc.outRect, CANVAS.x / px.x, CANVAS.y / px.y, CANVAS.w / px.x, CANVAS.h / px.y);
            glUniform4f(g_loc.inRect, in.box.x / px.x, in.box.y / px.y, tex->m_size.x / px.x, tex->m_size.y / px.y);
            glBindVertexArray(shader->getUniformLocation(SHADER_SHADER_VAO));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glBindVertexArray(0);
            tex->unbind();
            gl->blend(true);
            return {.framebuffer = OUT, .box = CANVAS};
        }
    };

    // The blurred background with the lens of the window being poured on this
    // monitor drawn into it, bent as the window is; null when there is none, or
    // it could not be made, and the plain blur is what there is.
    static SP<Render::IFramebuffer> lens(CRenderContext& ctx, SP<ITexture> blurred, float bezel, float refraction, float dispersion, float specular, float lightAngle,
                                         float brightness, float saturation) {
        const auto PMONITOR = ctx.m_data.pMonitor.lock();
        if (!PMONITOR || !blurred)
            return nullptr;
        const auto    CURRENT = ctx.m_data.currentWindow.lock();
        CTransformer* found   = nullptr;
        for (auto* t : g_live) {
            const auto W = t->window.lock();
            if (t->dead || !t->drawn.valid || !W || W->m_monitor.lock() != PMONITOR)
                continue;
            if (!found || W == CURRENT)
                found = t;
        }
        if (!found || !ensureLensShader()) {
            g_lensWhy = !found ? std::format("no pour (live {})", g_live.size()) : "shader";
            return nullptr;
        }
        const auto     W  = found->window.lock();
        const float    k  = PMONITOR->m_scale;
        const Vector2D px = PMONITOR->m_transformedSize;
        const auto     OUT = g_pHyprRenderer->getWorkBuffer(ctx);
        if (!OUT || !OUT->getTexture() || OUT->getTexture() == blurred) {
            g_lensWhy = "buffer";
            return nullptr;
        }
        const Vector2D SIZE = OUT->getTexture()->m_size;

        const Vector2D at   = (W->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + W->presentation().floatingOffset() - PMONITOR->m_position) * k;
        const Vector2D size = W->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT) * k;

        auto  guard = g_pHyprRenderer->bindTempFB(ctx, OUT);
        auto* gl    = g_pHyprOpenGL.get();
        gl->blend(false);
        gl->scissor(ctx, (const pixman_box32*)nullptr);
        gl->setViewport(0, 0, SIZE.x, SIZE.y);
        auto shader = gl->useShader(g_lensShader);
        gl->setActiveTexture(GL_TEXTURE0);
        blurred->bind();
        blurred->setTexParameter(GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        blurred->setTexParameter(GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        blurred->setTexParameter(GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        blurred->setTexParameter(GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        shader->setUniformInt(SHADER_TEX, 0);
        const auto& D = found->drawn;
        glUniform4f(g_lensLoc.win, D.win[0], D.win[1], D.win[2], D.win[3]);
        glUniform2f(g_lensLoc.sink, found->sinkL * k / px.x, found->sinkR * k / px.x);
        glUniform1f(g_lensLoc.sinkY, found->sinkY * k / px.y);
        glUniform1f(g_lensLoc.bend, D.bend);
        glUniform1f(g_lensLoc.slide, D.slide);
        glUniform1f(g_lensLoc.flipY, g_cfg.genieFlip->value() ? 1.F : 0.F);
        glUniform4f(g_lensLoc.surf, at.x / px.x, at.y / px.y, (at.x + size.x) / px.x, (at.y + size.y) / px.y);
        glUniform2f(g_lensLoc.monPx, px.x, px.y);
        glUniform1f(g_lensLoc.radius, W->presentation().rounding() * k);
        glUniform1f(g_lensLoc.bezel, bezel * k);
        glUniform1f(g_lensLoc.refraction, refraction * k);
        glUniform1f(g_lensLoc.dispersion, dispersion);
        glUniform1f(g_lensLoc.specular, specular);
        const float deg = lightAngle * (float)M_PI / 180.F;
        glUniform2f(g_lensLoc.lightDir, std::cos(deg), std::sin(deg));
        glUniform1f(g_lensLoc.brightness, brightness);
        glUniform1f(g_lensLoc.saturation, saturation);
        glBindVertexArray(shader->getUniformLocation(SHADER_SHADER_VAO));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindVertexArray(0);
        blurred->unbind();
        gl->blend(true);
        return OUT;
    }

    static PHLWINDOW windowAt(const std::string& address) {
        uintptr_t addr = 0;
        try {
            addr = std::stoull(address, nullptr, 16);
        } catch (...) { return nullptr; }
        for (auto const& w : Desktop::windowState()->windows())
            if (rc<uintptr_t>(w.get()) == addr)
                return w;
        return nullptr;
    }

    static void drop(CTransformer* t) {
        const auto PWINDOW = t->window.lock();
        if (!PWINDOW) {
            std::erase(g_live, t);
            return;
        }
        const auto PMONITOR = PWINDOW->m_monitor.lock();
        t->dead             = true;
        PWINDOW->effects().transformers()->removeInactive(); // frees t
        if (PMONITOR)
            g_pHyprRenderer->damageMonitor(PMONITOR);
    }

    static void dropFor(PHLWINDOW w) {
        for (auto* t : std::vector<CTransformer*>(g_live))
            if (t->window.lock() == w)
                drop(t);
    }

    // While a window is on its way: a frame every tick, and each one's end seen to.
    static void tick() {
        for (auto* t : std::vector<CTransformer*>(g_live)) {
            const auto PWINDOW = t->window.lock();
            if (!PWINDOW || !PWINDOW->mapped()) {
                drop(t);
                continue;
            }
            const auto  NOW = Time::steadyNow();
            const float age = std::chrono::duration<float, std::milli>(NOW - t->made).count();
            if (const auto PMONITOR = PWINDOW->m_monitor.lock())
                g_pHyprRenderer->damageMonitor(PMONITOR);
            if (t->out) {
                // Never drawn (its workspace is not showing): nothing to play.
                if (!t->start && age > 250.F)
                    t->start = NOW - std::chrono::milliseconds(sc<int>(t->ms) + 1);
                if (t->over() && !t->said) {
                    t->said   = true;
                    t->landed = NOW;
                    IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{.event = "genie", .data = std::format("out,0x{:x}", rc<uintptr_t>(PWINDOW.get()))});
                }
                const bool away = PWINDOW->m_workspace && PWINDOW->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL;
                if (t->said && (away || std::chrono::duration<float, std::milli>(NOW - *t->landed).count() > 1500.F))
                    drop(t);
            } else {
                // Back to being maximized: Hyprland starts fading the windows it
                // hides as soon as it is placed, and they would be gone before it
                // has come out of the icon. They stay until it has, then go.
                const bool MAX = PWINDOW->m_workspace && Fullscreen::controller()->isFullscreen(PWINDOW);
                // Said on every tick: focusing the window, which follows its being
                // placed, has Hyprland start the fade over again.
                if (t->start && MAX && !t->over()) {
                    t->held = true;
                    Animation::Workspace::overrideFullscreenFadeAmount(PWINDOW->m_workspace, 1.F, PWINDOW);
                }
                if (t->over()) {
                    if (t->held && MAX)
                        Animation::Workspace::overrideFullscreenFadeAmount(PWINDOW->m_workspace, 0.F, PWINDOW);
                    IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{.event = "genie", .data = std::format("in,0x{:x}", rc<uintptr_t>(PWINDOW.get()))});
                    drop(t);
                } else if (!t->start && age > 2000.F)
                    drop(t); // armed, and the window never came
            }
        }
    }

    static void arm() {
        if (!g_tick) {
            g_tick = makeShared<CEventLoopTimer>(
                std::nullopt,
                [](SP<CEventLoopTimer> self, void*) {
                    tick();
                    if (!g_live.empty())
                        self->updateTimeout(std::chrono::milliseconds(6));
                },
                nullptr);
            g_pEventLoopManager->addTimer(g_tick);
        }
        if (!g_tick->armed())
            g_tick->updateTimeout(std::chrono::milliseconds(6));
    }

    static std::string command(const std::string& request) {
        std::istringstream in(request);
        std::string        name, verb, address;
        in >> name >> verb >> address;
        if (verb == "status") {
            std::string out = std::format("live: {}\nbrought into a window's buffer: {}\nlens: {}\n", g_live.size(), g_rerouted, g_lensWhy);
            for (auto* t : g_live) {
                const auto W = t->window.lock();
                out += std::format("  {:x} {} started={} p={:.2f} held={} max={} ws={}\n", W ? rc<uintptr_t>(W.get()) : 0, t->out ? "out" : "in", t->start.has_value(), t->p(), t->held,
                                   W && Fullscreen::controller()->isFullscreen(W), W && W->m_workspace ? W->m_workspace->displayName() : "?");
            }
            return out;
        }
        if (!g_cfg.genie->value())
            return "off";
        const auto PWINDOW = windowAt(address);
        if (!PWINDOW || !PWINDOW->mapped())
            return "no window";
        if (verb == "cancel") {
            dropFor(PWINDOW);
            return "ok";
        }
        if (verb != "out" && verb != "in")
            return "unknown";
        float l = 0, r = 0, y = 0, ms = 500;
        if (!(in >> l >> r >> y))
            return "usage: genie out|in <address> <sinkLeft> <sinkRight> <sinkY> [ms]";
        in >> ms;
        if (!ensureShader())
            return "no shader";
        const auto PMONITOR = PWINDOW->m_monitor.lock();
        if (verb == "out" && (!PMONITOR || !PWINDOW->m_workspace || !PWINDOW->m_workspace->visible()))
            return "not showing";

        dropFor(PWINDOW);
        auto* t   = PWINDOW->effects().transformers()->emplace<CTransformer>();
        t->window = PWINDOW;
        t->out    = verb == "out";
        t->sinkL  = l;
        t->sinkR  = r;
        t->sinkY  = y;
        t->ms     = std::clamp(ms, 1.F, 5000.F);
        // Out from under a maximized window come the ones it hid, as it leaves and
        // not after: Hyprland would only bring them back once it is gone.
        if (t->out && Fullscreen::controller()->isFullscreen(PWINDOW))
            Animation::Workspace::overrideFullscreenFadeAmount(PWINDOW->m_workspace, 1.F, PWINDOW);
        arm();
        if (PMONITOR)
            g_pHyprRenderer->damageMonitor(PMONITOR);
        return "ok";
    }

    static void exit() {
        for (auto* t : std::vector<CTransformer*>(g_live))
            drop(t);
        g_live.clear();
        if (g_tick) {
            g_pEventLoopManager->removeTimer(g_tick);
            g_tick.reset();
        }
        if (g_shader)
            g_shader->destroy();
        g_shader.reset();
    }
}

// Windows under a maximized or fullscreen one.
//
// Hyprland fades them out as the window takes the screen, but 0.56 and 0.57 skip
// a fading window in both of their drawing passes, so they vanish at once: plain to
// see through a see-through window. These two put the fading windows back in the
// first pass, under the window that hides them, and keep them out of the second,
// which draws over it.
using FnWinBool = bool (*)(Desktop::View::CWindow*);
static CFunctionHook* g_hookFading = nullptr;
static CFunctionHook* g_hookOver   = nullptr;

static bool hkIsFadingOutUnderFullscreen(Desktop::View::CWindow* thisptr) {
    if (!g_cfg.fade->value() || !g_hookOver)
        return ((FnWinBool)g_hookFading->m_original)(thisptr);
    return false;
}

// A floating window that hangs off its screen is nudged by Hyprland as its
// desktop slides (CWindow::onWorkspaceAnimUpdate), by as much as it overhangs,
// and the nudge stays for as long as the desktop is off to one side. A capture
// of the window alone is drawn with that nudge too, so the picture comes back
// with the window pushed out of its own frame and an empty band where it was.
// A capture is of the window, wherever it is: drawn without the nudge.
//
// Hyprland 0.57 does that itself: a capture resolves the window's presentation
// with no workspace (CScreenshareFrame::renderWindow), and that leaves the nudge
// out. So the hook is not built there; set to 1 to have it back.
#define GLASS_CAPTURE_WITHOUT_NUDGE 0
#if GLASS_CAPTURE_WITHOUT_NUDGE
using FnFrame = void (*)(void*, Render::CRenderContext&);
static CFunctionHook* g_hookCapture = nullptr;

static void hkCaptureRenderWindow(void* thisptr, Render::CRenderContext& ctx) {
    std::vector<std::pair<PHLWINDOW, Vector2D>> nudged;
    for (auto const& w : Desktop::windowState()->windows()) {
        if (!w || w->presentation().floatingOffset() == Vector2D{})
            continue;
        nudged.emplace_back(w, w->presentation().floatingOffset());
        w->presentation().clearFloatingOffset();
    }
    ((FnFrame)g_hookCapture->m_original)(thisptr, ctx);
    for (auto& [w, was] : nudged)
        w->presentation().setFloatingOffset(was);
}
#endif

static bool hkShouldRenderOverFullscreen(Desktop::View::CWindow* thisptr) {
    if (!g_cfg.fade->value())
        return ((FnWinBool)g_hookOver->m_original)(thisptr);
    return thisptr->isAllowedOverFullscreen();
}
