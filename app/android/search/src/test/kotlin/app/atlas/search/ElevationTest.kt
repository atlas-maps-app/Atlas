package app.atlas.search

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ElevationTest {
    /** The peaks' board's cases (the app's `LookPeaksTest`), and the numbers that are no height (Search's G5). */
    @Test
    fun aHeightIsOneNumberOfMetresAboveTheSea() {
        assertEquals(2052.0, Elevation.metres("2052")!!, 1e-9)
        assertEquals(1234.5, Elevation.metres("1,234.5")!!, 1e-9)
        assertEquals(1234.5, Elevation.metres("1234,5")!!, 1e-9)
        assertEquals(712.0, Elevation.metres("712 m")!!, 1e-9)
        assertEquals(2052.0, Elevation.metres("2052;2050")!!, 1e-9)
        assertNull(Elevation.metres("abc"))
        assertNull(Elevation.metres("99999"))
        assertNull(Elevation.metres(null))
        for (v in listOf("NaN", "Infinity", "-Infinity", "1e20", "4000 ft")) assertNull(v, Elevation.metres(v))
    }
}
