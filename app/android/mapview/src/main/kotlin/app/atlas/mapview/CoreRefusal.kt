package app.atlas.mapview

/**
 * Whether the core refuses this map, and why ([MapController.coreRefused], T2's honest state): its map turned off for
 * the session ([off]), or this map refused at its bind ([refusedAtBind]); both gone once the core's map is on again at a
 * window ([on]: FrameSource.on, at each attach, as after an off of losses alone its new try made it again), which says
 * whether this map must be bound again. MapController's own core cannot run on the JVM (MapCore calls the native
 * library), so the refusal's steps are held here, where MapController takes them from.
 */
internal class CoreRefusal {
    /** Why, as the honest state says it; null while the core draws this map. */
    var reason: String? = null
        private set

    /** Whether the core's map is off for losses of its device alone (the honest state's own line). */
    var losses = false
        private set

    private var bindRefused = false

    /** The core turned its map off for the session ([why]; [losses]: of losses alone). A refusal said before stays. */
    fun off(why: String, losses: Boolean) {
        if (reason != null) return
        reason = "the core turned the map off: $why"
        this.losses = losses
    }

    /** The core refused this map at its bind ([why]; [losses]: its map off for losses alone). */
    fun refusedAtBind(why: String, losses: Boolean) {
        reason = "the core could not draw the map: $why"
        this.losses = losses
        bindRefused = true
    }

    /** The core's map is on at a window: the refusal goes. True where this map must be bound again (its bind refused). */
    fun on(): Boolean {
        val again = bindRefused
        reason = null
        losses = false
        bindRefused = false
        return again
    }
}
