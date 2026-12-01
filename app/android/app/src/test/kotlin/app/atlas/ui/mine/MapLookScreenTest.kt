package app.atlas.ui.mine

import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertIsNotSelected
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isSelectable
import androidx.compose.ui.test.isToggleable
import androidx.compose.ui.test.junit4.StateRestorationTester
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onLast
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performImeAction
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.performTextReplacement
import androidx.compose.ui.test.performTouchInput
import app.atlas.Services
import app.atlas.mapview.MapEngine
import app.atlas.mapview.Theme
import app.atlas.mapview.palette.Palette
import app.atlas.mapview.palette.PaletteCode
import app.atlas.mapview.palette.PaletteFlags
import app.atlas.mapview.palette.Preset
import app.atlas.mapview.palette.Slot
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.services.SettingsKeys
import app.atlas.testing.keepFixtureForecast
import app.atlas.testing.settle
import app.atlas.testing.testServices
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import org.robolectric.shadows.ShadowToast

/**
 * The Map look and Colour the map as a person uses them, through the real navigation: each of the lead's eight
 * decisions of 17 November held by what the screens do (a preset's tap, the two Tones, the editor's leave, its draft,
 * Save, a code typed in, day and night, the words).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class MapLookScreenTest {
    @get:Rule
    val compose = createComposeRule()

    private fun phone(palettes: Boolean = true): Services =
        testServices(places = false).apply { keepFixtureForecast() }.let { if (palettes) MineFixtures.withPalettes(it, drawn = false) else it }

    private fun show(dest: Dest, services: Services): BackStackNavigator {
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.MapLook(), dest).distinct())
        compose.setContent { AtlasRoot(services, nav) }
        compose.settle(30_000)
        return nav
    }

    private fun Services.edit(block: (androidx.datastore.preferences.core.MutablePreferences) -> Unit) = runBlocking { settings.edit(block) }
    private fun Services.prefs() = runBlocking { settings.data.first() }
    private fun Services.saved() = MapLookModel.savedOf(prefs()[SettingsKeys.MAP_PALETTES])

    /** Waits until [check] holds (a write reaches the settings on its own thread, then the screen), then checks it once more. */
    private fun soon(check: () -> Unit) {
        runCatching { compose.waitUntil(10_000) { runCatching(check).isSuccess } }
        check()
    }

    /** The hex field's text: the picked colour as the editor holds it. */
    private fun hex(): String = compose.onNode(hasContentDescription("Hex colour")).fetchSemanticsNode().config[SemanticsProperties.EditableText].text

    private fun switch(name: String) = compose.onNode(hasContentDescription(name) and isToggleable())

    private fun lightness() = compose.onNode(hasContentDescription("Lightness", substring = true))

    /** The Lightness slider's words (its name and value), as TalkBack reads them. */
    private fun lightnessSaid(): String = lightness().fetchSemanticsNode().config[SemanticsProperties.ContentDescription].single()

    private fun change() {
        lightness().performSemanticsAction(SemanticsActions.SetProgress) { it(0.25f) }
        compose.settle()
    }

    // 1 and 2: a look is whole, a tap shows it; the guesses are the user's.
    @Test
    fun aPresetsTapBringsItsWholeLookAndTheControlsMoveButTheGuessesStay() {
        val s = phone()
        s.edit {
            it[SettingsKeys.MAP_TONE_ON] = true
            it[SettingsKeys.MAP_TONE] = 1.4f
            MapLookWrites.switch(it, PaletteFlags.NO_GUESSES, true)
        }
        show(Dest.MapLook(), s)
        // Ink brings the Tone off, and the strength the user had stays for the switch to bring back
        compose.onAllNodesWithText("Ink").onFirst().performScrollTo().performClick()
        compose.settle()
        soon { switch("Tone").assertIsOff() }
        soon { compose.onNodeWithText("Paper").assertIsSelected() }
        soon { switch("Atlas’s guesses").assertIsOff() }
        switch("Tone").performClick()
        compose.settle()
        soon { assertEquals(true, s.prefs()[SettingsKeys.MAP_TONE_ON]) }
        soon { assertEquals(1.4f, s.prefs()[SettingsKeys.MAP_TONE]) }
        // Real colour brings its grass and its Tone; the guesses stay off
        compose.onAllNodesWithText("Real colour").onFirst().performScrollTo().performClick()
        compose.settle()
        soon { switch("Tone").assertIsOn() }
        soon { assertEquals(1f, s.prefs()[SettingsKeys.MAP_TONE]) }
        soon { compose.onNodeWithText("Grass").assertIsSelected() }
        soon { switch("Atlas’s guesses").assertIsOff() }
        soon { assertEquals(Preset.REAL, MapLookModel.current(s.prefs()[SettingsKeys.MAP_PALETTE]).base) }
        val real = MapLookModel.current(s.prefs()[SettingsKeys.MAP_PALETTE])
        assertEquals(Preset.REAL, real.base)
        assertEquals(PaletteFlags.GRASS or PaletteFlags.NO_GUESSES, real.switches)
        assertTrue(real.colours.isEmpty())
        // a tap on the look the map draws changes nothing
        soon { assertEquals(Preset.REAL, MapLookModel.current(s.prefs()[SettingsKeys.MAP_PALETTE]).base) }
        val before = s.prefs()
        compose.onAllNodesWithText("Real colour").onFirst().performScrollTo().performClick()
        compose.settle()
        Thread.sleep(500)
        compose.waitForIdle()
        assertEquals(before, s.prefs())
    }

    // 3: one Tone, shown alike on both.
    @Test
    fun theToneReadsTheSameOnTheMapLookAndOnTheLayersSheet() {
        val s = phone()
        val nav = show(Dest.MapLook(), s)
        for ((on, strength, said) in listOf(Triple(true, 0f, "Off"), Triple(false, 1.4f, "Off"), Triple(true, 1.4f, "140 %"))) {
            s.edit { it[SettingsKeys.MAP_TONE_ON] = on; it[SettingsKeys.MAP_TONE] = strength }
            compose.settle()
            soon { assertTrue("Map look, $on $strength", compose.onAllNodesWithText(said).fetchSemanticsNodes().isNotEmpty()) }
            soon { if (said == "Off") switch("Tone").assertIsOff() else switch("Tone").assertIsOn() }
            compose.runOnUiThread { nav.go(Dest.Layers) }
            compose.settle(30_000)
            switch("Tone").performScrollTo()
            soon { assertTrue("Layers, $on $strength", compose.onAllNodesWithText(said).fetchSemanticsNodes().isNotEmpty()) }
            soon { if (said == "Off") switch("Tone").assertIsOff() else switch("Tone").assertIsOn() }
            compose.runOnUiThread { nav.back() }
            compose.settle()
        }
    }

    // 3: the Map look's strength shows on the map while the finger drags, and is kept when it lifts; off is 0.
    @Test
    fun theMapLooksToneDragsTheMapAlong() {
        val s = phone()
        s.edit { it[SettingsKeys.MAP_TONE_ON] = true; it[SettingsKeys.MAP_TONE] = 1f }
        show(Dest.MapLook(), s)
        val track = compose.onNode(hasContentDescription("Tone 100 %"))
        track.performTouchInput {
            down(centerLeft + androidx.compose.ui.geometry.Offset(width * 0.5f, 0f))
            moveTo(centerLeft + androidx.compose.ui.geometry.Offset(width * 0.62f, 0f))
            moveTo(centerLeft + androidx.compose.ui.geometry.Offset(width * 0.75f, 0f))
        }
        compose.waitForIdle()
        assertEquals(1.5f, MapEngine.tone, 0.051f)
        soon { assertEquals(1f, s.prefs()[SettingsKeys.MAP_TONE]) }
        compose.onNode(hasContentDescription("Tone", substring = true) and hasContentDescription("%", substring = true)).performTouchInput {
            moveTo(centerLeft)
            up()
        }
        compose.settle()
        // dragged to the off end: off, and the strength kept is the one it had
        soon { assertEquals(false, s.prefs()[SettingsKeys.MAP_TONE_ON]) }
        soon { assertEquals(1f, s.prefs()[SettingsKeys.MAP_TONE]) }
        soon { switch("Tone").assertIsOff() }
    }

    // 3: the Layers sheet writes the Tone the same way.
    @Test
    fun theLayersSheetsToneSwitchBringsTheLastStrengthBack() {
        val s = phone()
        s.edit { it[SettingsKeys.MAP_TONE_ON] = true; it[SettingsKeys.MAP_TONE] = 0f }
        show(Dest.Layers, s)
        // a strength of 0 is off; the switch brings today's back where there was no other
        switch("Tone").performScrollTo().assertIsOff().performClick()
        compose.settle()
        soon { assertEquals(true, s.prefs()[SettingsKeys.MAP_TONE_ON]) }
        soon { assertEquals(1f, s.prefs()[SettingsKeys.MAP_TONE]) }
    }

    // 4: the ring and the line tell the truth.
    @Test
    fun theLineSaysAPresetIsChangedOnceItsToneIs() {
        val s = phone()
        show(Dest.MapLook(), s)
        compose.onAllNodesWithText("Quiet").onFirst().performScrollTo().performClick()
        compose.settle()
        soon { compose.onNode(hasText("Quiet") and SemanticsMatcher.keyIsDefined(SemanticsProperties.Selected)).assertIsSelected() }
        switch("Tone").performClick()
        compose.settle()
        soon { assertTrue(compose.onAllNodesWithText("Quiet · changed").fetchSemanticsNodes().isNotEmpty()) }
        assertTrue(compose.onAllNodes(SemanticsMatcher.expectValue(SemanticsProperties.Selected, true) and hasText("Quiet")).fetchSemanticsNodes().isEmpty())
    }

    // 5: Colour the map never loses work silently.
    @Test
    fun leavingTheEditorWithAChangeAsks() {
        val s = phone()
        val nav = show(Dest.ColourMap, s)
        change()
        compose.onNode(hasContentDescription("Close")).performClick()
        compose.settle()
        assertEquals(Dest.ColourMap, nav.stack.last())
        compose.onNodeWithText("Keep editing").performClick()
        compose.settle()
        assertEquals(Dest.ColourMap, nav.stack.last())
        compose.onNode(hasContentDescription("Close")).performClick()
        compose.settle()
        compose.onNodeWithText("Discard").performClick()
        compose.settle()
        soon { assertEquals(Dest.MapLook(), nav.stack.last()) }
        assertEquals(MapLookModel.current(null), MapEngine.palette)
        assertEquals(1, s.saved().size)
    }

    @Test
    fun theEditorsDraftSurvivesTheAppBeingKilled() {
        val s = phone()
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.MapLook(), Dest.ColourMap))
        val restore = StateRestorationTester(compose)
        restore.setContent { AtlasRoot(s, nav) }
        compose.settle(30_000)
        val opened = hex()
        change()
        val changed = hex()
        assertNotEquals(opened, changed)
        restore.emulateSavedInstanceStateRestore()
        compose.settle(30_000)
        assertEquals(changed, hex())
        compose.onNode(hasContentDescription("Close")).performClick()
        compose.settle()
        compose.onNodeWithText("Keep editing").assertExists()
    }

    /**
     * A save cut by the screen being made again (a rotation while the write waits) leaves an editor whose Save saves:
     * `saving` was kept across it, so Save did nothing for ever (the reviewer, 18 November, finding 12). Another write
     * holds the settings meanwhile, so the save waits as a slow write makes it wait.
     */
    @Test
    fun aSaveCutByTheScreenBeingMadeAgainLeavesSaveWorking() {
        val s = phone(palettes = false)
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.MapLook(), Dest.ColourMap))
        val restore = StateRestorationTester(compose)
        restore.setContent { AtlasRoot(s, nav) }
        compose.settle(30_000)
        change()
        compose.onNodeWithText("Save").performClick()
        compose.settle()
        compose.onNode(hasContentDescription("Name of the palette")).performTextReplacement("Brighter")
        compose.settle()
        val holding = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val other = kotlin.concurrent.thread { runBlocking { s.settings.edit { holding.countDown(); release.await() } } }
        assertTrue(holding.await(10, java.util.concurrent.TimeUnit.SECONDS))
        compose.onNode(hasTestTag("save-sheet")).performClick()
        compose.waitForIdle()
        restore.emulateSavedInstanceStateRestore()
        release.countDown()
        other.join(10_000)
        compose.settle(30_000)
        // the cut save wrote nothing; the editor is back, and its Save saves
        assertEquals(emptyList<String>(), s.saved().map { it.name })
        if (compose.onAllNodes(hasTestTag("save-sheet")).fetchSemanticsNodes().isEmpty()) {
            compose.onNodeWithText("Save").performClick()
            compose.settle()
            compose.onNode(hasContentDescription("Name of the palette")).performTextReplacement("Brighter")
            compose.settle()
        }
        compose.onNode(hasTestTag("save-sheet")).performClick()
        compose.settle()
        soon { assertEquals(listOf("Brighter"), s.saved().map { it.name }) }
    }

    @Test
    fun saveSavesOnceUnderTheNameGivenAndSaysSo() {
        val s = phone(palettes = false)
        val nav = show(Dest.ColourMap, s)
        change()
        compose.onNodeWithText("Save").performClick()
        compose.settle()
        compose.onNode(hasContentDescription("Name of the palette")).performTextReplacement("Brighter")
        // a double tap: both in one frame, before the first can close anything
        val tap = compose.onNode(hasTestTag("save-sheet")).fetchSemanticsNode().config[SemanticsActions.OnClick].action!!
        compose.runOnUiThread {
            tap()
            tap()
        }
        compose.settle()
        soon { assertEquals(listOf("Brighter"), s.saved().map { it.name }) }
        soon { assertEquals(Dest.MapLook(), nav.stack.last()) }
        soon { assertEquals("Saved as Brighter", ShadowToast.getTextOfLatestToast()) }
    }

    @Test
    fun holdingBeforeShowsWhatTheMapDrewAsTheEditorOpened() {
        val s = phone()
        s.edit { MapLookWrites.take(it, Palette(Preset.QUIET)) }
        show(Dest.ColourMap, s)
        change()
        assertNotEquals(Palette(Preset.QUIET), MapEngine.palette)
        val before = compose.onNode(hasContentDescription("Hold to see the map as it was"))
        before.performSemanticsAction(SemanticsActions.OnClick)
        compose.waitForIdle()
        assertEquals(Palette(Preset.QUIET), MapEngine.palette)
        before.performSemanticsAction(SemanticsActions.OnClick)
        compose.waitForIdle()
        assertNotEquals(Palette(Preset.QUIET), MapEngine.palette)
    }

    // 6: day and night in the header.
    @Test
    fun theHeaderChoosesDayOrNight() {
        val s = phone()
        show(Dest.MapLook(), s)
        compose.onNode(hasContentDescription("Night")).performClick()
        compose.settle()
        soon { assertEquals(Theme.NIGHT.name, s.prefs()[SettingsKeys.MAP_THEME]) }
        soon { compose.onNode(hasContentDescription("Night")).assertIsSelected() }
        compose.onNode(hasContentDescription("Auto")).performClick()
        compose.settle()
        soon { assertEquals(Theme.AUTO.name, s.prefs()[SettingsKeys.MAP_THEME]) }
    }

    // 8: a code typed or pasted, with the right words for each failure.
    @Test
    fun aCodeTypedInSaysWhatIsWrongWithIt() {
        val s = phone()
        show(Dest.MapLook(), s)
        compose.onNode(hasText("Add from a code")).performScrollTo().performClick()
        compose.settle()
        val field = compose.onNode(hasContentDescription("Palette code"))
        val good = PaletteCode.write(Palette(Preset.SEPIA, mapOf(Slot.WATER to 0x123456)))
        val wrong = good.dropLast(1) + (if (good.last() == '0') '1' else '0')
        val canal = s.saved().single().code
        for ((text, said) in listOf(
            "hello" to "That isn’t a palette code: they start with AT1-",
            "AT1-SEPIA" to "A letter is wrong or missing: check the code",
            wrong to "A letter is wrong or missing: check the code",
            "AT2-SEPIA-K7QF2-M4XRB" to "This palette is from a newer Atlas: update Atlas to add it",
            "AT1-NOPE-K7QF2-M4XRB" to "This palette is from a newer Atlas: update Atlas to add it",
            canal to "Already yours, as Canal evening",
        )) {
            field.performTextReplacement(text)
            compose.onNodeWithText("Add").performClick()
            compose.settle()
            soon { assertTrue("$text: $said", compose.onAllNodesWithText(said).fetchSemanticsNodes().isNotEmpty()) }
        }
        assertEquals(1, s.saved().size)
        field.performTextReplacement("Grey canal\n$good")
        compose.onNodeWithText("Add").performClick()
        compose.settle()
        soon { assertEquals(listOf("Canal evening", "Grey canal"), s.saved().map { it.name }) }
        soon { assertEquals("Added Grey canal", ShadowToast.getTextOfLatestToast()) }
    }

    @Test
    fun aSavedPaletteThisAtlasCantReadIsShownAndCanBeDeleted() {
        val s = phone()
        s.edit { it[SettingsKeys.MAP_PALETTES] = it[SettingsKeys.MAP_PALETTES] + "\nAT1-NOPE-K7QF2-M4XRB\tFrom the future" }
        show(Dest.MapLook(), s)
        compose.onNodeWithText("From the future").performScrollTo()
        compose.onNodeWithText("From a newer Atlas: update Atlas to see it").assertExists()
        compose.onNode(hasContentDescription("Delete From the future")).performClick()
        compose.onNodeWithText("Delete").performClick()
        compose.settle()
        soon { assertEquals(listOf("Canal evening"), s.saved().map { it.name }) }
    }

    /**
     * Saved palettes are written by their code, not their place in the list (the reviewer, 18 November, finding 12): a
     * second tap on Delete before the list is drawn again deleted the palette that moved into the place. Another write
     * holds the settings meanwhile, as a slow write does.
     */
    @Test
    fun aSecondDeleteBeforeTheListIsDrawnAgainDeletesNoOtherPalette() {
        val s = phone()
        s.edit { it[SettingsKeys.MAP_PALETTES] = it[SettingsKeys.MAP_PALETTES] + "\nAT1-NOPE-K7QF2-M4XRB\tFrom the future\nAT1-NOPE-K7QF3-M4XRC\tAlso from it" }
        show(Dest.MapLook(), s)
        compose.onNodeWithText("From the future").performScrollTo()
        compose.onNode(hasContentDescription("Delete From the future")).performClick()
        compose.settle()
        val holding = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val other = kotlin.concurrent.thread { runBlocking { s.settings.edit { holding.countDown(); release.await() } } }
        assertTrue(holding.await(10, java.util.concurrent.TimeUnit.SECONDS))
        val delete = compose.onNodeWithText("Delete")
        delete.performClick()
        delete.performClick()
        compose.waitForIdle()
        release.countDown()
        other.join(10_000)
        compose.settle()
        soon { assertEquals(listOf("Canal evening", "Also from it"), s.saved().map { it.name }) }
    }

    /**
     * A saved palette is its name and its code together, in the sheet as in the rows (the app maintainer, 23 November,
     * round 1d's point 9): two of one code, the sheet opened from the second shows the second, renames it and follows
     * it under its new name, and its Delete deletes it and no other.
     */
    @Test
    fun theSheetOfTheSecondOfTwoPalettesOfOneCodeIsTheSeconds() {
        val s = phone()
        val canal = s.saved().single()
        s.edit { it[SettingsKeys.MAP_PALETTES] = MapLookModel.textOf(listOf(canal, SavedPalette("Canal copy", canal.code)))!! }
        show(Dest.MapLook(), s)
        compose.onNode(hasContentDescription("Share Canal copy")).performScrollTo().performClick()
        compose.settle()
        val field = compose.onNode(hasContentDescription("Name of the palette"))
        fun named() = field.fetchSemanticsNode().config[SemanticsProperties.EditableText].text
        assertEquals("Canal copy", named())
        field.performTextReplacement("Canal again")
        field.performImeAction()
        compose.settle()
        soon { assertEquals(listOf("Canal evening", "Canal again"), s.saved().map { it.name }) }
        // the sheet is still the second's, under its new name
        soon { assertEquals("Canal again", named()) }
        compose.onAllNodes(hasContentDescription("Delete Canal again")).onLast().performClick()
        compose.settle()
        compose.onAllNodesWithText("Delete").onLast().performClick()
        compose.settle()
        soon { assertEquals(listOf(canal), s.saved()) }
    }

    /** The sheet's Delete tapped twice in one frame deletes its palette and no other (round 1d's point 9). */
    @Test
    fun theSheetsDeleteTappedTwiceDeletesOne() {
        val s = phone()
        val canal = s.saved().single()
        val ink = SavedPalette("Ink", PaletteCode.write(Palette(Preset.INK)))
        val sepia = SavedPalette("Sepia", PaletteCode.write(Palette(Preset.SEPIA)))
        s.edit { it[SettingsKeys.MAP_PALETTES] = MapLookModel.textOf(listOf(canal, ink, sepia))!! }
        show(Dest.MapLook(), s)
        compose.onNode(hasContentDescription("Share Ink")).performScrollTo().performClick()
        compose.settle()
        compose.onAllNodes(hasContentDescription("Delete Ink")).onLast().performClick()
        compose.settle()
        val tap = compose.onAllNodesWithText("Delete").onLast().fetchSemanticsNode().config[SemanticsActions.OnClick].action!!
        compose.runOnUiThread {
            tap()
            tap()
        }
        compose.settle()
        soon { assertEquals(listOf(canal, sepia), s.saved()) }
    }

    /**
     * Two saved palettes on one code: a tap on the second's row rings it, and Colour the map opens from it and its Save
     * replaces it, "Mine" as it was (the app maintainer, 30 November, round 1e's point 8; the reader S2's finding 3: by
     * the code alone the tap did nothing, the ring and the line meant the first, and Save wrote over "Mine").
     */
    @Test
    fun theSecondOfTwoPalettesOfOneCodeIsTheOneTappedAndSaved() {
        val s = phone(palettes = false)
        val mine = SavedPalette("Mine", PaletteCode.write(Palette(Preset.INK)))
        val copy = SavedPalette("Mine copy", mine.code)
        s.edit {
            it[SettingsKeys.MAP_PALETTES] = MapLookModel.textOf(listOf(mine, copy))!!
            MapLookWrites.take(it, mine.palette!!, mine)
        }
        val nav = show(Dest.MapLook(), s)
        fun row(name: String) = compose.onNode(hasText(name) and isSelectable())
        row("Mine").performScrollTo().assertIsSelected()
        row("Mine copy").performScrollTo().performClick()
        compose.settle()
        soon { row("Mine copy").assertIsSelected() }
        row("Mine").assertIsNotSelected()
        assertEquals(copy.name, s.prefs()[SettingsKeys.MAP_LOOK_FROM_NAME])
        // and the line under the presets says it (round 1e's C12)
        soon { lineSays("Mine copy") }
        compose.runOnUiThread { nav.go(Dest.ColourMap) }
        compose.settle(30_000)
        change()
        compose.onNodeWithText("Save").performClick()
        compose.settle()
        val offered = compose.onNode(hasContentDescription("Name of the palette")).fetchSemanticsNode().config[SemanticsProperties.EditableText].text
        assertEquals("the name offered is the copy's", "Mine copy", offered)
        compose.onNode(hasTestTag("save-sheet")).performClick()
        compose.settle()
        soon { assertEquals(Dest.MapLook(), nav.stack.last()) }
        val after = s.saved()
        assertEquals(listOf("Mine", "Mine copy"), after.map { it.name })
        assertEquals("Mine is as it was", mine, after[0])
        assertNotEquals("the copy is replaced", mine.code, after[1].code)
        soon { row("Mine copy").performScrollTo().assertIsSelected() }
    }

    /** That the line under the presets says [name]: the one text of it that is no row's. */
    private fun lineSays(name: String) {
        assertEquals("the line says $name", 1, compose.onAllNodes(hasText(name) and !isSelectable()).fetchSemanticsNodes().size)
    }

    /** Colour the map from the Map look: a change, Save, the name offered, saved under it; then back on the Map look. */
    private fun saveFromColourTheMap(nav: BackStackNavigator, offered: String) {
        compose.runOnUiThread { nav.go(Dest.ColourMap) }
        compose.settle(30_000)
        change()
        compose.onNodeWithText("Save").performClick()
        compose.settle()
        val name = compose.onNode(hasContentDescription("Name of the palette")).fetchSemanticsNode().config[SemanticsProperties.EditableText].text
        assertEquals("the name offered", offered, name)
        compose.onNode(hasTestTag("save-sheet")).performClick()
        compose.settle()
        soon { assertEquals(Dest.MapLook(), nav.stack.last()) }
    }

    /**
     * Renaming the palette the look came from carries the look's source with it (round 1e's C11): two palettes on one
     * code, the look from "Mine copy", renamed "Evening" in its sheet. "Evening" is ringed and named in the line, and
     * Colour the map's Save replaces "Evening", "Mine" as it was.
     */
    @Test
    fun renamingThePaletteTheLookCameFromCarriesTheLook() {
        val s = phone(palettes = false)
        val mine = SavedPalette("Mine", PaletteCode.write(Palette(Preset.INK)))
        val copy = SavedPalette("Mine copy", mine.code)
        s.edit {
            it[SettingsKeys.MAP_PALETTES] = MapLookModel.textOf(listOf(mine, copy))!!
            MapLookWrites.take(it, copy.palette!!, copy)
        }
        val nav = show(Dest.MapLook(), s)
        fun row(name: String) = compose.onNode(hasText(name) and isSelectable())
        compose.onNode(hasContentDescription("Share Mine copy")).performScrollTo().performClick()
        compose.settle()
        val field = compose.onNode(hasContentDescription("Name of the palette"))
        field.performTextReplacement("Evening")
        field.performImeAction()
        compose.settle()
        soon { assertEquals(listOf("Mine", "Evening"), s.saved().map { it.name }) }
        assertEquals("Evening", s.prefs()[SettingsKeys.MAP_LOOK_FROM_NAME])
        compose.onAllNodes(hasContentDescription("Close")).onLast().performClick()
        compose.settle()
        soon { row("Evening").assertIsSelected() }
        row("Mine").assertIsNotSelected()
        soon { lineSays("Evening") }
        saveFromColourTheMap(nav, offered = "Evening")
        val after = s.saved()
        assertEquals(listOf("Mine", "Evening"), after.map { it.name })
        assertEquals("Mine is as it was", mine, after[0])
        assertNotEquals("Evening is replaced", mine.code, after[1].code)
    }

    /**
     * A phone whose look kept its code alone (from before round 1e), with two palettes on that code, reads the first as
     * the look's source, as it did then (round 1e's C13): the ring, the line, and Colour the map's Save, which replaces
     * the first, the second as it was.
     */
    @Test
    fun aLookWithItsCodeAloneCameFromTheFirstOfTwo() {
        val s = phone(palettes = false)
        val mine = SavedPalette("Mine", PaletteCode.write(Palette(Preset.INK)))
        val copy = SavedPalette("Mine copy", mine.code)
        s.edit {
            it[SettingsKeys.MAP_PALETTES] = MapLookModel.textOf(listOf(mine, copy))!!
            MapLookWrites.take(it, mine.palette!!, mine)
            it.remove(SettingsKeys.MAP_LOOK_FROM_NAME)
        }
        assertEquals(mine.code, s.prefs()[SettingsKeys.MAP_LOOK_FROM])
        val nav = show(Dest.MapLook(), s)
        fun row(name: String) = compose.onNode(hasText(name) and isSelectable())
        row("Mine").performScrollTo().assertIsSelected()
        row("Mine copy").assertIsNotSelected()
        lineSays("Mine")
        saveFromColourTheMap(nav, offered = "Mine")
        val after = s.saved()
        assertEquals(listOf("Mine", "Mine copy"), after.map { it.name })
        assertNotEquals("Mine is replaced", mine.code, after[0].code)
        assertEquals("the copy is as it was", copy, after[1])
    }

    /**
     * A save that landed though the screen was made again before it went back is not saved again (the app maintainer,
     * 23 November, round 1d's point 10): Save under the same name makes no "Brighter 2". The settings' write cannot be
     * cut here mid-write (the store has no seam for it), so the test makes what such a cut leaves: the palette saved,
     * then the editor made again with its name sheet open.
     */
    @Test
    fun aSaveThatLandedBeforeTheScreenWasMadeAgainIsNotSavedTwice() {
        val s = phone(palettes = false)
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.MapLook(), Dest.ColourMap))
        val restore = StateRestorationTester(compose)
        restore.setContent { AtlasRoot(s, nav) }
        compose.settle(30_000)
        change()
        compose.onNodeWithText("Save").performClick()
        compose.settle()
        compose.onNode(hasContentDescription("Name of the palette")).performTextReplacement("Brighter")
        compose.settle()
        // the save's write, landed
        val working = MapEngine.palette
        s.edit { MapLookWrites.save(it, working, "Brighter", null) }
        assertEquals(listOf("Brighter"), s.saved().map { it.name })
        restore.emulateSavedInstanceStateRestore()
        compose.settle(30_000)
        if (compose.onAllNodes(hasTestTag("save-sheet")).fetchSemanticsNodes().isEmpty()) {
            compose.onNodeWithText("Save").performClick()
            compose.settle()
            compose.onNode(hasContentDescription("Name of the palette")).performTextReplacement("Brighter")
            compose.settle()
        }
        compose.onNode(hasTestTag("save-sheet")).performClick()
        compose.settle()
        soon { assertEquals(Dest.MapLook(), nav.stack.last()) }
        assertEquals(listOf("Brighter"), s.saved().map { it.name })
        soon { assertEquals("Saved as Brighter", ShadowToast.getTextOfLatestToast()) }
    }
}
