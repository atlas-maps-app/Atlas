package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

/**
 * A region's store closed under a reader, before it is detached (the app maintainer, 19 November, B3): `Regions` reads
 * a snapshot, so a store closed by an update or a delete can still be asked. It answers nothing; the other regions'
 * answers stand, and no question throws to the reader.
 */
class RegionsClosedStoreTest {
    private val dir: File = Files.createTempDirectory("atlas-regions").toFile()

    @After
    fun tearDown() {
        dir.deleteRecursively()
    }

    /** A store of three cafés named [name] 1 to 3, north of [lat]. */
    private fun store(name: String, first: Long, lat: Double): PlaceStore {
        val f = File(dir, "$name.db")
        PlaceStore.open(f).use { s ->
            s.importPlaces((0L..2L).map { i ->
                Place(OsmId(OsmType.NODE, first + i), LatLon(lat + i * 1e-4, 4.88), mapOf("amenity" to "cafe", "name" to "$name ${i + 1}"))
            }, regionName = name)
        }
        return PlaceStore.open(f, refile = false)
    }

    @Test
    fun aClosedStoreSaysSoAsTheStoreIsClosed() {
        val s = store("gone", 1, 52.0)
        s.close()
        val e = assertThrows(StoreClosedException::class.java) { s.get(OsmId(OsmType.NODE, 1)) }
        assertTrue(e is IllegalStateException)
        assertEquals("The store is closed", e.message)
    }

    @Test
    fun aStoreClosedButStillAttachedAnswersNothingAndTheOthersStand() {
        val open = store("open", 1, 52.37)
        val gone = store("gone", 101, 50.0)
        val regions = Regions(listOf(gone, open))
        // west, south, east, north
        val everywhere = BBox(3.0, 49.0, 6.0, 53.0)
        val byOpen = BBox(4.87, 52.36, 4.89, 52.38)
        val byGone = BBox(4.87, 49.99, 4.89, 50.01)
        fun ids(r: List<PlaceRecord>) = r.map { it.place.key }.sorted()
        gone.close()
        assertEquals(open.size, regions.size)
        assertEquals(open.bounds, regions.bounds)
        assertNotNull(regions.get(OsmId(OsmType.NODE, 1)))
        assertNull(regions.get(OsmId(OsmType.NODE, 101)))
        assertEquals(3, regions.inBox(everywhere).size)
        assertEquals(0, regions.inBox(byGone).size)
        assertEquals(3, regions.inBox(byOpen).size)
        assertEquals(3, regions.byTag("amenity", "cafe").size)
        assertEquals(3, regions.byTag("amenity", "cafe", everywhere).size)
        assertEquals(ids(open.byCategory(listOf("drinks"))), ids(regions.byCategory(listOf("drinks"))))
        assertEquals(ids(open.byBrand(listOf("albertheijn-1cf55d"))), ids(regions.byBrand(listOf("albertheijn-1cf55d"))))
        assertEquals(ids(open.text("open 2")), ids(regions.text("open 2")))
        assertTrue(regions.text("open 2").isNotEmpty())
        assertEquals(0, regions.text("gone 2").size)
        assertEquals(open.estimate("amenity", "cafe"), regions.estimate("amenity", "cafe"))
        assertEquals(open.estimate(everywhere), regions.estimate(everywhere))
        assertNull(regions.outline(OsmId(OsmType.NODE, 101)))
        open.close()
        // every store closed: an empty answer, not a throw
        assertEquals(0, regions.size)
        assertNull(regions.bounds)
        assertEquals(0, regions.inBox(everywhere).size)
        assertEquals(0, regions.text("open 2").size)
        assertEquals(0, regions.estimate("amenity", "cafe"))
    }

    /** A closed store holds no point (S2): `covers` answers false and throws nothing, its bounds read before or not. */
    @Test
    fun aClosedStoreHoldsNoPoint() {
        val at = LatLon(52.3701, 4.88)
        val read = store("read", 1, 52.37)
        assertTrue(read.covers(at))
        read.close()
        assertFalse(read.covers(at))
        assertFalse(read.coversAll(BBox(4.8799, 52.3700, 4.8801, 52.3702)))
        val never = store("never", 11, 52.37)
        never.close()
        assertFalse(never.covers(at))
        assertFalse(Regions(listOf(read, never)).covers(at))
    }
}
