package app.atlas.search

import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.places.Presets
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The kinds' half of the typo vocabulary ([KindWords.vocabulary]), which StoreBytesTest no longer holds: its dump takes
 * out what the kinds' names add, as they come from the tables of the day (the app maintainer's verdict on round 1e, B1).
 * So it is held here by what a search does with it.
 */
class KindVocabularyTest {
    /**
     * A kind's word of four letters that no place is named with is forgiven a typo, and counts the kind's places: of two
     * words one typo away, with the same first letter and length, the one more places have comes first.
     */
    @Test
    fun aKindsWordOfFourLettersIsForgivenATypoAndCountsItsPlaces() {
        // read from the tables of the day, so that the test says so where they change
        assertEquals("the bank's English name", listOf("bank"), SearchText.indexWords(Presets.byId("amenity/bank")!!.name("en")))
        PlaceStore.inMemory().use { s ->
            s.importPlaces(
                listOf(
                    Place(OsmId(OsmType.NODE, 1), LatLon(52.370, 4.880), mapOf("amenity" to "bank", "name" to "ING")),
                    Place(OsmId(OsmType.NODE, 2), LatLon(52.371, 4.881), mapOf("amenity" to "bank", "name" to "ABN AMRO")),
                    Place(OsmId(OsmType.NODE, 3), LatLon(52.372, 4.882), mapOf("amenity" to "bank", "name" to "Rabo")),
                    // a word one letter from it, which one place is named with
                    Place(OsmId(OsmType.NODE, 4), LatLon(52.373, 4.883), mapOf("amenity" to "cafe", "name" to "Bang")),
                ),
            )
            assertEquals(3, s.byPreset(listOf("amenity/bank")).size)
            assertTrue("no place is named with the kind's word", s.byTag("name", "Bank").isEmpty())
            val near = s.fuzzyWords("banx")
            assertTrue(near.toString(), "bank" in near)
            assertEquals(near.toString(), listOf("bank", "bang"), near.filter { it == "bank" || it == "bang" })
        }
    }
}
