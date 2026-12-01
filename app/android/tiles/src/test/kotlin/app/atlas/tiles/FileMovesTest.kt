package app.atlas.tiles

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.io.IOException

/** [FileMoves.moveIn]: a region's good old file is never deleted before its new one is in (round 1e's point 4). */
class FileMovesTest {
    private val dir = tempDir("moves")

    /** In over an old file; and where the move in fails, the old file back (RegionEngine's test until round 1e). */
    @Test
    fun aMoveInPutsTheOldFileBackWhereTheNewCannotGoIn() {
        val target = File(dir, "a.db").apply { writeText("old") }
        val part = File(dir, "a.db.part").apply { writeText("new") }
        FileMoves.moveIn(part, target)
        assertEquals("new", target.readText())
        assertFalse(part.exists())
        assertTrue(runCatching { FileMoves.moveIn(File(dir, "gone.part"), target) }.exceptionOrNull() is IOException)
        assertEquals("new", target.readText())
        assertFalse(File(dir, "a.db.old").exists())
    }

    /**
     * An `.old` beside no file is the good old one of a move cut between its two steps: it is moved back before
     * anything else, never deleted as if it were a copy, whether or not the new file then goes in.
     */
    @Test
    fun anOldFileBesideNoneIsMovedBackFirst() {
        val target = File(dir, "b.db")
        val aside = FileMoves.aside(target).apply { writeText("old") }
        assertTrue(runCatching { FileMoves.moveIn(File(dir, "gone.part"), target) }.exceptionOrNull() is IOException)
        assertEquals("old", target.readText())
        assertFalse(aside.exists())
        // and with a part that goes in: the new file, and no `.old` left
        aside.writeText("older"); target.delete()
        FileMoves.moveIn(File(dir, "b.db.part").apply { writeText("new") }, target)
        assertEquals("new", target.readText())
        assertFalse(aside.exists())
    }

    /** An `.old` beside the file it was moved aside for is older than both: it goes. */
    @Test
    fun anOldFileBesideItsNewOneGoes() {
        val target = File(dir, "c.db").apply { writeText("current") }
        val aside = FileMoves.aside(target).apply { writeText("older") }
        FileMoves.moveIn(File(dir, "c.db.part").apply { writeText("new") }, target)
        assertEquals("new", target.readText())
        assertFalse(aside.exists())
    }

    /**
     * Where the old file cannot be moved aside, the move throws and the old file stays: never deleted to make room
     * (the reader S1's 3a). The system's move fails here where this disk would not let it.
     */
    @Test
    fun anOldFileThatCannotBeMovedAsideStays() {
        val target = File(dir, "d.db").apply { writeText("old") }
        val part = File(dir, "d.db.part").apply { writeText("new") }
        var plain = true
        val rename: (File, File) -> Boolean = { from, to ->
            when {
                to == FileMoves.aside(target) -> false
                from == part && plain -> { plain = false; false }
                else -> from.renameTo(to)
            }
        }
        assertTrue(runCatching { FileMoves.moveIn(part, target, rename) }.exceptionOrNull() is IOException)
        assertEquals("old", target.readText())
        assertEquals("new", part.readText())
    }

    /**
     * Where the new file cannot go in and the old one cannot come back, the move throws and the old file's bytes stay
     * on the disk, at `.old`: never deleted as if they were a copy (round 1e's C1). The system's moves fail here where
     * this disk would let them.
     */
    @Test
    fun anOldFileThatCannotComeBackStaysAside() {
        val target = File(dir, "e.db").apply { writeText("old") }
        val part = File(dir, "e.db.part").apply { writeText("new") }
        val aside = FileMoves.aside(target)
        val rename: (File, File) -> Boolean = { from, to ->
            when {
                from == part -> false
                from == aside && to == target -> false
                else -> from.renameTo(to)
            }
        }
        assertTrue(runCatching { FileMoves.moveIn(part, target, rename) }.exceptionOrNull() is IOException)
        assertFalse(target.exists())
        assertEquals("old", aside.readText())
        assertEquals("new", part.readText())
    }

    /**
     * A part that is not there moves nothing: the move throws, the old file is at its path, and it was never moved
     * aside for a part that could not come (round 1e's C2).
     */
    @Test
    fun aPartThatIsGoneMovesNothing() {
        val target = File(dir, "f.atlas").apply { writeText("old") }
        val asked = ArrayList<Pair<String, String>>()
        val rename: (File, File) -> Boolean = { from, to -> asked += from.name to to.name; from.renameTo(to) }
        assertTrue(runCatching { FileMoves.moveIn(File(dir, "f.atlas.part"), target, rename) }.exceptionOrNull() is IOException)
        assertEquals("old", target.readText())
        assertFalse(FileMoves.aside(target).exists())
        assertEquals(emptyList<Any>(), asked.filter { it.first == target.name })
    }
}
