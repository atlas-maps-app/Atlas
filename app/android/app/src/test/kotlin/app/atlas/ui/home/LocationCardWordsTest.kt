package app.atlas.ui.home

import android.content.Context
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.text.TextLayoutResult
import androidx.test.core.app.ApplicationProvider
import app.atlas.R
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.testing.settle
import app.atlas.testing.shotsDir
import app.atlas.testing.testServices
import com.github.takahirom.roborazzi.captureRoboImage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File

/**
 * The Map home's card that asks for the location says what your position is for and where it goes. On a narrow phone
 * those words are shown whole in each of the app's languages, neither cut nor off the screen: one test a language, and
 * one PNG each to look at (`home_location_<language>.png`).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w360dp-h800dp-xhdpi")
class LocationCardWordsTest {
    @get:Rule
    val compose = createComposeRule()

    @Test
    fun theWordsAreWholeInEnglish() = whole("en")

    @Test
    @Config(qualifiers = "nl-w360dp-h800dp-xhdpi")
    fun theWordsAreWholeInDutch() = whole("nl")

    @Test
    @Config(qualifiers = "de-w360dp-h800dp-xhdpi")
    fun theWordsAreWholeInGerman() = whole("de")

    @Test
    @Config(qualifiers = "fr-w360dp-h800dp-xhdpi")
    fun theWordsAreWholeInFrench() = whole("fr")

    private fun whole(language: String) {
        val context = ApplicationProvider.getApplicationContext<Context>()
        assertEquals("the phone's language", language, context.resources.configuration.locales[0].language)
        val words = context.getString(R.string.home_location_text)
        // no demo location, and the phone's own not allowed yet: the home asks
        val services = testServices(demo = false)
        compose.setContent { AtlasRoot(services, BackStackNavigator(listOf(Dest.Home())), dark = false) }
        compose.settle()
        val node = compose.onNodeWithText(words, useUnmergedTree = true).fetchSemanticsNode()
        val laid = ArrayList<TextLayoutResult>()
        node.config[SemanticsActions.GetTextLayoutResult].action?.invoke(laid)
        val text = laid.single()
        assertFalse(
            "cut after ${text.lineCount} lines: $words",
            text.hasVisualOverflow || (0 until text.lineCount).any { text.isLineEllipsized(it) },
        )
        val screen = compose.onRoot().fetchSemanticsNode().boundsInRoot
        val at = node.boundsInRoot
        assertTrue(
            "the words lie at $at on a screen of $screen",
            at.top >= screen.top && at.bottom <= screen.bottom && at.left >= screen.left && at.right <= screen.right,
        )
        // the picture is to look at: the map is given a moment to come to rest, and is taken as it is where it does not
        try {
            compose.settleScreen(20_000)
        } catch (e: AssertionError) {
            // not at rest: as it is
        }
        val shot = File(shotsDir, "home_location_$language.png")
        compose.onRoot().captureRoboImage(shot.absolutePath)
        assertTrue(shot.isFile && shot.length() > 1000)
    }
}
