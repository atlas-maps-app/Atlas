package app.atlas

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StoreKeysTest {
    /** A key that cannot be read is not another file (the app maintainer, 19 November, B4): the four cases. */
    @Test
    fun aFileIsReplacedOnlyWhereBothItsKeysAreKnownAndDiffer() {
        assertTrue(Services.replacedFile("inode 1", "inode 2"))
        assertFalse(Services.replacedFile("inode 1", "inode 1"))
        // the file went between the listing and the look, or the system says no key: unknown, not replaced
        assertFalse(Services.replacedFile("inode 1", null))
        assertFalse(Services.replacedFile(null, "inode 2"))
    }
}
