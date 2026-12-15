package app.atlas.ui.mine

import android.content.res.Configuration
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.atlas.R
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.testing.settle
import app.atlas.testing.testServices
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.util.Locale

/**
 * About & licences as it reads, from its nodes, not a picture: Atlas's own licence where the screen states it, so a name
 * written into the screen or a string in place of the list's ("MIT License") is red. MineStateTest holds the list.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class AboutWordsTest {
    @get:Rule
    val compose = createComposeRule()

    private val context get() = RuntimeEnvironment.getApplication()

    /** The licence's name as the list states it, from the README's Licence section (MineStateTest holds the two equal). */
    private val name = "GNU General Public License, version 3 only"

    private fun about() {
        val services = testServices()
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.About))
        compose.setContent { AtlasRoot(services, nav) }
        compose.settle(30_000)
    }

    @Test
    fun theLicencesNameStandsUnderTheClosingSentence() {
        assertEquals(name, Licences.load(context).atlas.licence)
        about()
        // each text's own node, the name scrolled into view (the sentence above it then is too): a node out of view has
        // empty bounds in the root
        val sentence = compose.onNodeWithText(context.getString(R.string.mine_about_own_licence), useUnmergedTree = true)
        val under = compose.onNodeWithText(name, useUnmergedTree = true)
        under.performScrollTo()
        compose.waitForIdle()
        val s = sentence.fetchSemanticsNode().boundsInRoot
        val n = under.fetchSemanticsNode().boundsInRoot
        assertTrue("both in view: the sentence $s, the name $n", s.height > 0f && n.height > 0f)
        assertTrue("the name ($n) under the sentence ($s)", n.top >= s.bottom - 0.5f && n.left < s.right && n.right > s.left)
    }

    @Test
    fun theTopCardOpensAtlasWithItsNameItsCopyrightLineAndTheGplsText() {
        about()
        compose.onNodeWithText(context.getString(R.string.mine_about_tag)).performClick()
        compose.waitUntil(20_000) { compose.onAllNodes(hasText("GNU GENERAL PUBLIC LICENSE", substring = true)).fetchSemanticsNodes().isNotEmpty() }
        compose.waitForIdle()
        compose.onNodeWithText(Licences.ATLAS).assertExists()
        compose.onNodeWithText(name).assertExists()
        compose.onNodeWithText("Copyright (c) 2026 atlas-maps-app").assertExists()
        compose.onNodeWithText("Version 3, 29 June 2007", substring = true).assertExists()
    }

    @Test
    fun noLanguageCallsAtlasMitOnItsTopCardOrUnderItsList() {
        // The tag on the top card and the closing sentence, in each of the app's languages: the GPL, never MIT.
        val mit = Regex("""\bMIT\b""")
        for (lang in listOf("en", "nl", "de", "fr")) {
            val config = Configuration(context.resources.configuration).apply { setLocale(Locale.forLanguageTag(lang)) }
            val local = context.createConfigurationContext(config)
            for (id in listOf(R.string.mine_about_tag, R.string.mine_about_own_licence)) {
                val words = local.getString(id)
                assertFalse("$lang: $words", mit.containsMatchIn(words))
                assertTrue("$lang: $words", words.contains("GPL") || words.contains("GNU General Public License"))
            }
        }
    }
}
