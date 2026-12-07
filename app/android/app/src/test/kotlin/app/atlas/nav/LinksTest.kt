package app.atlas.nav

import app.atlas.geo.CoordinateFormat
import app.atlas.geo.LatLon
import app.atlas.mapview.palette.Palette
import app.atlas.mapview.palette.PaletteCode
import app.atlas.mapview.palette.Preset
import app.atlas.mapview.palette.Slot
import app.atlas.ui.mine.MapLookModel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LinksTest {
    /**
     * A palette's link and its message come through whole, however many colours it has of its own: they were cut at 400
     * letters, so 49 colours or more did not (the app maintainer, 23 November, round 1d's point 11).
     */
    @Test
    fun aPalettesLinkKeepsAsManyLettersAsTheMapLookDoes() {
        val every = Palette(Preset.TODAY, Slot.entries.associateWith { (it.today + 0x010101) and 0xFFFFFF })
        val code = PaletteCode.write(every)
        assertTrue("${code.length} letters", code.length > 400)
        val message = MapLookModel.message("Every colour", code)
        assertTrue(message.length <= MapLookModel.TEXT_MAX)
        assertEquals(listOf(Dest.Home(), Dest.MapLook(message)), Links.forText(message))
        assertEquals(listOf(Dest.Home(), Dest.MapLook(MapLookModel.link(code))), Links.forUri(MapLookModel.link(code)))
        val read = MapLookModel.find((Links.forText(message)!!.last() as Dest.MapLook).code)
        assertEquals(MapLookModel.Found.Ok(every, "Every colour"), read)
    }

    /** A code written with spaces between its groups, as the Map look reads one typed so, is a palette, not a search. */
    @Test
    fun aPalettesCodeWrittenWithSpacesIsThePalette() {
        val code = PaletteCode.write(Palette(Preset.SEPIA, mapOf(Slot.WATER to 0x123456)))
        val spaced = code.replace('-', ' ')
        assertEquals(listOf(Dest.Home(), Dest.MapLook(spaced)), Links.forText(spaced))
        assertEquals(listOf(Dest.Home(), Dest.MapLook("Mine: $spaced")), Links.forText("Mine: $spaced"))
        // words that only start like one stay a search
        assertEquals(listOf(Dest.Home(), Dest.Search("AT1 tickets")), Links.forText("AT1 tickets"))
    }

    @Test
    fun geoPointOpensTheMapThereWithWhatIsHere() {
        val s = Links.forUri("geo:52.37452,4.88377?z=18")!!
        assertEquals(Dest.Home(52.37452, 4.88377, 18.0), s[0])
        // the map goes to a link's point; a long press's keeps the view
        assertEquals(Dest.WhatsHere(52.37452, 4.88377, go = true), s[1])
    }

    @Test
    fun aStackIsTheMapAtTheLinksPointWithTheLinksScreenOver() {
        // what a cold start opens on; while the app runs, the screen over the map lands on top of the screens open
        assertEquals(
            listOf(Dest.Home(52.37452, 4.88377, 17.0), Dest.WhatsHere(52.37452, 4.88377, go = true)),
            Links.forUri("geo:52.37452,4.88377"),
        )
        assertEquals(
            listOf(Dest.Home(52.37452, 4.88377, 17.0), Dest.Place(52.37452, 4.88377, name = "Westerkerk")),
            Links.forUri("geo:0,0?q=52.37452,4.88377(Westerkerk)"),
        )
        assertEquals(listOf(Dest.Home(52.37, 4.87, 19.0), Dest.Place(52.37, 4.87, "n240316872")), Links.forUri("https://www.openstreetmap.org/node/240316872#map=19/52.37000/4.87000"))
        // no point of their own: the map where it is
        assertEquals(listOf(Dest.Home(), Dest.Place(osmId = "w99205257")), Links.forUri("https://www.openstreetmap.org/way/99205257"))
        assertEquals(listOf(Dest.Home(), Dest.Search("coffee shop")), Links.forUri("geo:0,0?q=coffee+shop"))
        assertEquals(listOf(Dest.Home(), Dest.Search("Albert Heijn Westermarkt")), Links.forText("Albert Heijn Westermarkt"))
        // a map view is the map alone, at its view
        assertEquals(listOf<Dest>(Dest.Home(52.3745, 4.8838, 17.0)), Links.forUri("https://www.openstreetmap.org/#map=17/52.3745/4.8838"))
    }

    @Test
    fun whatsHereKeepsTheBuildingAPressNamed() {
        val pressed = Dest.WhatsHere(52.37452, 4.88377, "w266556292")
        assertEquals(pressed, Dest.parse(pressed.route))
        assertEquals(Dest.WhatsHere(52.37452, 4.88377), Dest.parse(Dest.WhatsHere(52.37452, 4.88377).route))
        assertEquals(Dest.WhatsHere(52.37452, 4.88377, go = true), Dest.parse(Dest.WhatsHere(52.37452, 4.88377, go = true).route))
    }

    @Test
    fun geoLabelledPointOpensThePlace() {
        val s = Links.forUri("geo:0,0?q=52.37452,4.88377(Westerkerk)")!!
        assertEquals(Dest.Place(52.37452, 4.88377, name = "Westerkerk"), s.last())
    }

    @Test
    fun geoQuerySearches() {
        assertEquals(Dest.Search("coffee shop"), Links.forUri("geo:0,0?q=coffee+shop")!!.last())
        assertEquals(Dest.Search("Prinsengracht 263"), Links.forUri("geo:0,0?q=Prinsengracht%20263")!!.last())
    }

    @Test
    fun osmElementLinksOpenThePlace() {
        assertEquals(Dest.Place(osmId = "w99205257"), Links.forUri("https://www.openstreetmap.org/way/99205257")!!.last())
        val withView = Links.forUri("https://www.openstreetmap.org/node/240316872#map=19/52.37000/4.87000")!!
        assertEquals(Dest.Place(52.37, 4.87, "n240316872"), withView.last())
        assertEquals(Dest.Home(52.37, 4.87, 19.0), withView.first())
    }

    @Test
    fun osmMapViewsMoveTheMapAndMarkersShowThePoint() {
        assertEquals(listOf<Dest>(Dest.Home(52.3745, 4.8838, 17.0)), Links.forUri("https://www.openstreetmap.org/#map=17/52.3745/4.8838"))
        val marker = Links.forUri("https://www.openstreetmap.org/?mlat=52.3745&mlon=4.8838#map=18/52.3745/4.8838")!!
        assertEquals(Dest.WhatsHere(52.3745, 4.8838, go = true), marker.last())
    }

    @Test
    fun sharedTextWithCoordinatesOrAPlusCode() {
        assertEquals(Dest.WhatsHere(52.3745, 4.8838, go = true), Links.forText("52.3745, 4.8838")!!.last())
        assertEquals(Dest.WhatsHere(52.3745, 4.8838, go = true), Links.forText("Look: https://www.openstreetmap.org/?mlat=52.3745&mlon=4.8838")!!.last())
        val code = CoordinateFormat.plusCode(LatLon(52.37452, 4.88377))
        val s = Links.forText(code)!!
        val p = (s.last() as Dest.WhatsHere).at
        assertTrue("$code → $p", app.atlas.geo.Geo.distance(p, LatLon(52.37452, 4.88377)) < 20)
    }

    @Test
    fun otherSharedTextIsASearch() {
        assertEquals(Dest.Search("Albert Heijn Westermarkt"), Links.forText("Albert Heijn Westermarkt")!!.last())
        assertNull(Links.forText("   "))
    }

    @Test
    fun geoPointWithASearchSearchesThere() {
        // RFC 5870 / Android: geo:lat,lon?q=words is a search for the words near that point.
        val s = Links.forUri("geo:52.37452,4.88377?q=apotheek")!!
        assertEquals(Dest.Home(52.37452, 4.88377, 17.0), s.first())
        assertEquals(Dest.Search("apotheek"), s.last())
        // The same point repeated in q, with no label, is just the point.
        assertEquals(Dest.WhatsHere(52.37452, 4.88377, go = true), Links.forUri("geo:52.37452,4.88377?q=52.37452,4.88377")!!.last())
    }

    @Test
    fun shortOsmDomainElementLinks() {
        assertEquals(Dest.Place(osmId = "n240316872"), Links.forUri("https://osm.org/node/240316872")!!.last())
    }

    @Test
    fun anOsmLinkWhoseNumberIsTooLargeForAnIdOpensNoPlace() {
        // OsmId.parse threw on it out of MainActivity's intent handling: Atlas closed as the link opened it
        assertNull(Links.forUri("https://www.openstreetmap.org/node/99999999999999999999"))
        assertEquals(listOf<Dest>(Dest.Home(52.3745, 4.8838, 17.0)), Links.forUri("https://www.openstreetmap.org/node/99999999999999999999#map=17/52.3745/4.8838"))
        val shared = "See https://osm.org/way/123456789012345678901234567890"
        assertEquals(Dest.Search(shared), Links.forText(shared)!!.last())
    }
}
