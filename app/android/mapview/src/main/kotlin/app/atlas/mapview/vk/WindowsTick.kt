package app.atlas.mapview.vk

/**
 * The windows' tick (loadfacts' verdict of 14 December 2026, mend 1): while the camera's place waits for its window and
 * the windows work or wait, or the place's pack comes, the map looks at them again at each tick: their facts into its
 * status and [app.atlas.mapview.MapState.wait] ([note]), and the canvas drawn again with the pill's words ([draw]). One
 * tick for both, so the wait App reads moves as the pill does, at rest too, where nothing else asks the map to look
 * while a step runs (until then the tick drew the canvas alone, and the wait moved with the next camera, input or
 * step's end: about once a minute while an answer came). Main thread.
 */
internal class WindowsTick(
    /** Runs the tick after a delay, ms (the main thread's postDelayed; a test's own clock). */
    private val post: (Runnable, Long) -> Unit,
    /** The next tick's delay where one is due, else null ([delay] of what the map knows); [again]: asked by a tick. */
    private val due: (again: Boolean) -> Long?,
    private val note: () -> Unit,
    private val draw: () -> Unit,
) {
    private var posted = false
    private var ticking = false

    private val run = Runnable {
        posted = false
        ticking = true
        try {
            note()
            draw()
        } finally {
            ticking = false
        }
        ask(again = true)
    }

    /**
     * Asks for a tick in [due]'s time where none is on its way: [again] from the tick itself, else from the map's own
     * look (its status noted at a place change, a frame, a step asked). The tick's own note asks nothing.
     */
    fun ask(again: Boolean = false) {
        if (posted || ticking) return
        val ms = due(again) ?: return
        posted = true
        post(run, ms)
    }

    companion object {
        /** The tick while the windows work or the place's pack comes: each second, the pill's words, the wait's bytes. */
        const val WORK_MS = 1_000L

        /** The tick while the windows wait to try again: every half minute, the minutes the pill counts down. */
        const val WAIT_MS = 30_000L

        /**
         * The next tick's delay, ms, where the camera's place waits for its window ([waits]: the core draws, the map is
         * online, the place is [MapPlace.WINDOWS]) and the windows' lanes are at [status] (null: no windows), the
         * place's pack coming or not ([coming]): [WAIT_MS] while they wait to try again, [WORK_MS] while they work or
         * the pack comes. A look of the map's own ([again] false) ticks once in [WORK_MS] while they rest too, so a
         * step it asked a moment before is followed from its start; a tick that finds them resting asks none. Null: no
         * tick.
         */
        fun delay(waits: Boolean, status: Windows.Status?, coming: Boolean, again: Boolean): Long? = when {
            !waits || status == null -> null
            coming -> WORK_MS
            status is Windows.Status.Waiting -> WAIT_MS
            status != Windows.Status.Idle -> WORK_MS
            again -> null
            else -> WORK_MS
        }
    }
}
