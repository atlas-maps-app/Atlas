package app.atlas.mapcore

import java.nio.ByteBuffer

/**
 * What the core asks the map for, on its render thread (plan-vector T9, Appendix D). Both calls must allocate nothing:
 * they run at every paced vsync while the map moves.
 */
interface FrameSource {
    /**
     * Writes the gesture camera for the frame of [vsyncNanos] into [out] (CameraState, through
     * `app.atlas.mapcore.state.CameraWriter`); false when nothing changed since the last camera it wrote (and no
     * [redraw] was asked since), and the core stops asking until [MapCore.requestFrame].
     */
    fun camera(vsyncNanos: Long, out: ByteBuffer): Boolean

    /**
     * The window shows nothing of the last frame (a new window, one Android cleared, the app back from the background):
     * the next [camera] writes the camera though it has not changed, so the core draws it. Any thread.
     */
    fun redraw() {}

    /** Frame [frame] was presented at [nanos] (CLOCK_MONOTONIC); post elsewhere to act on it. */
    fun presented(frame: Long, nanos: Long, complete: Boolean)

    /**
     * The core turned the map off for this session ([reason]: the device lost three times in a row, what draws not made
     * again after a loss counted among them, or the device not made again), once; no frame follows until [on]. Post
     * elsewhere to act on it.
     */
    fun off(reason: String) {}

    /**
     * The core's map is on at the window just attached: told at each attach it takes, after an off of losses alone too
     * (its one new try there made the device and the map again; [MapCore.offByLosses] says which off it was). Post
     * elsewhere to act on it.
     */
    fun on() {}
}
