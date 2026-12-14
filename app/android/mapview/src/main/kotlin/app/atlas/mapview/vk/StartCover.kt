package app.atlas.mapview.vk

import app.atlas.mapview.CoreState
import kotlin.math.max

/**
 * The paper over the core at the start (ENGINE.md step 3): until the core's first picture is whole (every tile drawn,
 * whatever still fades in: loadfacts, 1 December 2026) the map shows the paper alone (no frame, no "Loading"), which then
 * fades out over [FADE_MS], the core's picture showing under it from the fade's first step ([showing]), and nothing
 * covers the core's picture again. The core draws every place from then on, with its own cover where it has no tiles yet. Until 5 November the
 * transitional rule faded today's map (the renderer's port on the canvas) in and out over it per place; today's map
 * has left the phone.
 *
 * The fade waits while the core's picture is not whole, so the paper never shows a picture on its way. The paper is
 * drawn once while it waits (ENGINE.md's audit, B1: it was drawn again at every frame until the core's picture came):
 * only its fade's steps are frames. Main thread only, but for [started] and [showing], which other threads read.
 */
internal class StartCover {
    /** How much of the paper covers the core: 1 at the start, 0 once the core's first picture shows alone. */
    @Volatile
    var canvas: Float = 1f
        private set

    /** Whether the core's first picture has been shown alone (the start's paper gone). */
    val started: Boolean get() = canvas <= 0f

    /**
     * Whether the paper's fade has begun: the core's picture shows under it from then on, so what the core draws over
     * the map (the puck, labels, markers, routes) passes to it, and the map is ready where the picture is whole.
     */
    @Volatile
    var showing: Boolean = false
        private set

    /** The frames the paper was drawn again for while it waited for the core's picture (its `vk cover gone` line's). */
    var waited = 0

    /** The frames the paper was drawn again for while it faded. */
    var faded = 0

    private var lastMs = -1L
    private var fading = false
    private var paused = false

    /**
     * The cover at [nowMs], [coreReady] saying the core's picture is whole for the camera: true while the paper fades (a
     * frame is due for its next step); false while it waits for the picture (nothing changes until the core says it is
     * whole) or once it is gone.
     */
    fun update(nowMs: Long, coreReady: Boolean): Boolean {
        if (canvas <= 0f) return false
        val dt = if (lastMs < 0) 0L else max(0L, nowMs - lastMs)
        lastMs = nowMs
        // the paper stays as it is until the picture exists; a fade under way goes on from where it stopped
        if (!coreReady) {
            paused = fading
            return false
        }
        // the fade's first step starts now, not at the last update before the picture came; nor does a fade that
        // waited for the picture again jump by the wait
        val step = if (fading && !paused) dt else 0L
        fading = true
        showing = true
        paused = false
        canvas = max(0f, canvas - step.toFloat() / FADE_MS)
        return canvas > 0f
    }

    companion object {
        /** The paper's fade, ms (plan-vector §0.1's cross-fade). */
        const val FADE_MS = 300L

        /**
         * Whether the start's paper shows over a map: until [cover]'s core picture shows under it ([showing], its
         * fade's first step), or, with no core map made yet ([cover] null), while the app's core starts or is ready
         * ([app]). Not with no core in the process (the JVM's tests, previews) or the honest state: there the paper is
         * not a start's.
         */
        fun up(app: CoreState, cover: StartCover?): Boolean =
            if (cover != null) !cover.showing else app is CoreState.Starting || app is CoreState.Ready
    }
}
