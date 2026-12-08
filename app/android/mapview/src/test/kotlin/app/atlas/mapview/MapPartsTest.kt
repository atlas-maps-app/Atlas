package app.atlas.mapview

import app.atlas.mapcore.state.CameraWriter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The map's parts (MapParts.kt): a bit each of the camera state's parts, every one once; the defaults (alpha 22's
 * look for now: every part drawn but the plinths, the quays and the water's light but its reflections, the roofs'
 * edges and the clouds' shadows among those drawn); and the group switches.
 */
class MapPartsTest {
    @Test
    fun everyPartIsABitOfItsOwnAndEveryBitAPart() {
        // every part of the camera state, and the one switch of the app's own above them (the light cascades' trial)
        assertEquals(CameraWriter.PARTS + 1, MapPart.entries.size)
        assertEquals((1L shl CameraWriter.PARTS) - 1, MapParts.cameraBits(MapParts.bits(MapPart.entries.toSet())))
        assertEquals(1L shl MapParts.SWITCH_LIGHT_CASCADES, MapPart.LIGHT_CASCADES.bit)
        assertEquals(MapPart.LIGHT_CASCADES.bit, MapParts.bits(MapPart.entries.toSet()) ushr CameraWriter.PARTS shl CameraWriter.PARTS)
        assertEquals(1L shl CameraWriter.PART_RAIN, MapPart.RAIN.bit)
        assertEquals(1L shl CameraWriter.PART_FROSTED, MapPart.FROSTED.bit)
        // listed once each, under the group it is named after
        assertEquals(MapPart.entries.toSet(), MapPartGroup.entries.flatMap { it.listed }.toSet())
        assertEquals(MapPart.entries.size, MapPartGroup.entries.sumOf { it.listed.size })
    }

    @Test
    fun everyPartButThePlinthsTheQuaysTheWatersLightButItsReflectionsAndTheLitStreetsGlowIsDrawnByDefault() {
        // the user, 1 November, of the plinths: "And the thin dark band off by default"; then 4 November: "Alpha 22s
        // look by default for now. Haze, vignette and grain on, everything quay off, for water only reflections on",
        // and "And roof edges back on"
        val quays = setOf(MapPart.QUAYS, MapPart.QUAY_WATERLINES, MapPart.QUAY_TOPS)
        val water = setOf(MapPart.RIPPLE, MapPart.GLITTER, MapPart.RINGS, MapPart.GLINTS, MapPart.WATER_STREAKS)
        // and the light cascades' trial, off until its own switch (the user, 12 November: "Yes, try it")
        // and the lit streets' glow (the user, 6 December: "Glowing streets (maybe night effects in general but not as
        // severe) cost too much (Off by default)"): the night's other lights stay
        assertEquals(setOf(MapPart.PLINTHS, MapPart.LIGHT_CASCADES, MapPart.LIT_STREETS) + quays + water, MapParts.byDefault)
        assertEquals(
            listOf(MapPart.WET_CORES, MapPart.LAMP_POOLS, MapPart.LAMP_HALOS, MapPart.LAMP_STREAKS, MapPart.OPEN_GLOWS),
            MapPartGroup.NIGHT.listed.filter { it !in MapParts.byDefault },
        )
        assertTrue(!MapParts.lightCascades(MapParts.bits(MapParts.byDefault)))
        assertTrue(MapParts.lightCascades(MapParts.bits(MapParts.byDefault - MapPart.LIGHT_CASCADES)))
        // no group's switch turns it on: the night's, off then on, leaves it out
        val night = MapParts.toggled(MapParts.toggled(MapParts.byDefault, MapPartGroup.NIGHT), MapPartGroup.NIGHT)
        assertTrue(MapPart.LIGHT_CASCADES in night && MapPart.LAMP_POOLS !in night)
        // that switch, off then on, draws all of the night: the streets' glow too, as the water's streaks
        assertTrue(MapPart.LIT_STREETS !in night && MapPart.WATER_STREAKS !in night)
        assertTrue(MapPart.entries.filter { it !in MapParts.byDefault }.all { it.drawn })
        assertTrue(MapPart.REFLECTIONS.drawn && MapPart.ROOF_EDGES.drawn && MapPart.CLOUD_SHADOWS.drawn)
        assertEquals(
            setOf(MapPart.REFLECTIONS, MapPart.RIPPLE, MapPart.GLITTER, MapPart.RINGS, MapPart.GLINTS, MapPart.WATER_STREAKS),
            MapPartGroup.WATER_LIGHT.parts,
        )
    }

    @Test
    fun aGroupsSwitchTurnsAllOfItOffWhileAnyIsDrawnAndAllOfItOnWhenNoneIs() {
        val weather = MapPartGroup.WEATHER.parts
        assertTrue(MapPart.RAIN in weather && MapPart.CLOUD_SHADOWS in weather && MapPart.RINGS in weather)
        assertTrue(MapPart.WET_CORES in weather && MapPart.LAMP_STREAKS in weather)
        // from the defaults one tap leaves all of the weather out, the next takes it all in again, the rings on the
        // water among it, which the defaults leave out with the water's light
        val off = MapParts.toggled(MapParts.byDefault, MapPartGroup.WEATHER)
        assertEquals(MapParts.byDefault + weather, off)
        assertEquals(MapParts.byDefault - weather, MapParts.toggled(off, MapPartGroup.WEATHER))
        assertTrue(MapPart.RINGS in MapParts.byDefault)
        // with the clouds' shadows alone left out, one tap leaves the rest of the weather out too, the next takes it all in
        val cloudless = MapParts.toggled(setOf(MapPart.CLOUD_SHADOWS), MapPartGroup.WEATHER)
        assertTrue(cloudless.containsAll(weather))
        val on = MapParts.toggled(cloudless, MapPartGroup.WEATHER)
        assertTrue(on.none { it in weather })
        // what other groups' switches left out stays as it was
        val dry = MapPartGroup.WATER_LIGHT.parts
        val twice = MapParts.toggled(MapParts.toggled(dry, MapPartGroup.WEATHER), MapPartGroup.WEATHER)
        assertTrue(twice.containsAll(dry - weather))
        // all of the buildings are their walls, roofs and edges and every part of their facades
        assertEquals(MapPartGroup.BUILDINGS.listed.toSet() + MapPartGroup.FACADES.parts, MapPartGroup.BUILDINGS.parts)
        // the shadows, the sun's light and shade among them (the user, 4 November: "Toggle for the sun"), drawn by
        // default
        assertEquals(
            setOf(MapPart.BUILDING_SHADOWS, MapPart.SHADOW_BLUR, MapPart.PARK_SHADOWS, MapPart.SUN, MapPart.CLOUD_SHADOWS),
            MapPartGroup.SHADOWS.parts,
        )
        assertEquals(1L shl CameraWriter.PART_SUN, MapPart.SUN.bit)
        assertTrue(MapPart.SUN.drawn)
        // a quay wall's faces and a facade's flat detail each their own switch ("Every part gets its own switch")
        assertTrue(MapPartGroup.GROUND.listed.containsAll(setOf(MapPart.QUAYS, MapPart.QUAY_WATERLINES, MapPart.QUAY_TOPS)))
        assertTrue(MapPartGroup.FACADES.listed.containsAll(setOf(MapPart.SHOP_GLAZING, MapPart.PLINTHS, MapPart.CORNICES)))
        // a shop's front and its terrace each their own switch with the facades, its glow at night with the night's lights
        assertTrue(MapPartGroup.FACADES.listed.containsAll(setOf(MapPart.SHOPFRONTS, MapPart.TERRACES)))
        assertTrue(MapPart.OPEN_GLOWS in MapPartGroup.NIGHT.listed)
        // one part's switch alone
        assertEquals(MapParts.byDefault + MapPart.RAIN, MapParts.toggled(MapParts.byDefault, MapPart.RAIN))
        assertEquals(setOf(MapPart.RAIN), MapParts.toggled(setOf(MapPart.RAIN, MapPart.RIPPLE), MapPart.RIPPLE))
    }

    @Test
    fun thePartsReadBackFromTheirNames() {
        assertEquals(setOf(MapPart.RAIN, MapPart.LIT_STREETS), MapParts.named(setOf("RAIN", "LIT_STREETS", "NO_SUCH_PART")))
    }
}
