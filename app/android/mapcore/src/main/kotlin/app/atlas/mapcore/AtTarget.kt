package app.atlas.mapcore

/**
 * What a frame had at the camera's target (the core's scene::AtTarget, loadfacts part 4), as [FrameSource.presented]
 * carries it packed: what it drew at the L14 place under the target ([drawn]), whether a tile stood in for the one its
 * plan gives the place ([standIn]), what it wanted there and lacked ([wants]), and the reach the place's depth fell in
 * ([reach]). [packed] 0: no frame said it yet ([known] false). The bits are the core's (scene/AtTarget.hpp): 0 known,
 * 1-2 drawn, 3 stand-in, 4-5 wants, 6-7 reach.
 */
@JvmInline
value class AtTarget(val packed: Int) {
    /** What the frame drew over the target, the finest first. */
    enum class Drawn { NOTHING, WORLD, LEVEL, WINDOW }

    /**
     * What it wanted there and lacked: the place's window, a frame cell's level's tile holding it (wanted wherever no
     * pack on the phone holds one: it comes only where a country's tiles hold it), or nothing.
     */
    enum class Wants { NOTHING, LEVEL, WINDOW }

    /**
     * The reach the place's depth fell in: the windows' (one is wanted where no pack has the place), the cover's (its
     * tiles drawn, none wanted), the world's (only the world draws there).
     */
    enum class Reach { WINDOWS, LEVELS, WORLD }

    val known: Boolean get() = packed and 1 != 0
    val drawn: Drawn get() = Drawn.entries[(packed shr 1) and 3]
    val standIn: Boolean get() = packed and 8 != 0
    val wants: Wants get() = Wants.entries.getOrElse((packed shr 4) and 3) { Wants.NOTHING }
    val reach: Reach get() = Reach.entries.getOrElse((packed shr 6) and 3) { Reach.WORLD }

    override fun toString(): String =
        if (!known) "AtTarget(none)" else "AtTarget(drawn=$drawn, standIn=$standIn, wants=$wants, reach=$reach)"

    companion object {
        /** None yet: before the first frame, or with the map off. */
        val NONE = AtTarget(0)

        /** The fact as the core packs it (tests). */
        fun of(drawn: Drawn, wants: Wants, reach: Reach, standIn: Boolean = false): AtTarget =
            AtTarget(1 or (drawn.ordinal shl 1) or (if (standIn) 8 else 0) or (wants.ordinal shl 4) or (reach.ordinal shl 6))
    }
}
