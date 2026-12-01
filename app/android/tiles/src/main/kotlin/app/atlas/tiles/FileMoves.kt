package app.atlas.tiles

import java.io.File
import java.io.IOException

/**
 * Every move of a region's map pack, its tiles or its place store onto its path: a pack downloaded ([PackDownloader]),
 * a map built or places imported on the phone (RegionEngine). One function, so a good old file is never deleted before
 * its new one is in, on any of the four ways those files come (the app maintainer, 30 November, round 1e's point 4).
 * Not every file of a country: the routing layer's tiles and the world kept with a country move their own way.
 */
object FileMoves {
    /** Where [target]'s old file waits while its new one goes in. */
    fun aside(target: File): File = File(target.path + ".old")

    /**
     * Moves [part] in as [target].
     * - An `.old` beside no [target] is the old file of a move cut between its two steps (a kill, a full disk): the
     *   good one, so it is moved back before anything else, and never thrown away as if it were a copy.
     * - A [part] that is not there moves nothing: the move throws before the old file is touched. Moved aside for a part
     *   that cannot come, the old file would only come back, and a kill in between would leave it at `.old`, where
     *   nobody looks for a map's until its next move (round 1e's C2).
     * - Then the plain move, over the old file in one step; an `.old` left beside the file it was moved aside for goes.
     * - Where that fails (a folder in its place), the old file is moved aside, the new one moved in and the old one
     *   deleted; where the move in fails then, the old one is moved back and the move throws, the old one at `.old`
     *   where it cannot come back.
     *
     * [rename] is the system's move; tests give one that fails where the system will not on their disk.
     */
    fun moveIn(part: File, target: File, rename: (File, File) -> Boolean = { from, to -> from.renameTo(to) }) {
        val aside = aside(target)
        if (aside.exists() && !target.exists() && !rename(aside, target)) {
            throw IOException("The old ${target.name} could not be moved back from ${aside.name}")
        }
        if (!part.exists()) throw IOException("${part.name} is not there to be moved to ${target.name}")
        if (rename(part, target)) {
            if (aside.exists()) aside.deleteRecursively()
            return
        }
        // here [target] holds the old file wherever there is one: an `.old` beside it is older still
        if (aside.exists() && !aside.deleteRecursively()) throw IOException("${aside.name} is in the way of ${target.name}")
        val had = target.exists()
        if (had && !rename(target, aside)) throw IOException("The old ${target.name} could not be moved aside")
        if (!rename(part, target)) {
            if (had && !rename(aside, target)) throw IOException("${target.name} could not be moved in, nor the old one back")
            throw IOException("${part.name} could not be moved to ${target.name}")
        }
        if (had) aside.deleteRecursively()
    }
}
