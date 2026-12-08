package app.atlas.ui.mine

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
import app.atlas.testing.keepFixtureForecast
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
 * The Welcome's first step says where your position goes, and that sentence is long. On a narrow phone it is shown whole
 * in each of the app's languages, never cut to "…": one test a language, and one PNG each to look at
 * (`mine_welcome_1_<language>.png`).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w360dp-h800dp-xhdpi")
class WelcomeWordsTest {
    @get:Rule
    val compose = createComposeRule()

    @Test
    fun theSentenceIsWholeInEnglish() = whole("en")

    @Test
    @Config(qualifiers = "nl-w360dp-h800dp-xhdpi")
    fun theSentenceIsWholeInDutch() = whole("nl")

    @Test
    @Config(qualifiers = "de-w360dp-h800dp-xhdpi")
    fun theSentenceIsWholeInGerman() = whole("de")

    @Test
    @Config(qualifiers = "fr-w360dp-h800dp-xhdpi")
    fun theSentenceIsWholeInFrench() = whole("fr")

    private fun whole(language: String) {
        val context = ApplicationProvider.getApplicationContext<Context>()
        assertEquals("the phone's language", language, context.resources.configuration.locales[0].language)
        val words = context.getString(R.string.mine_welcome_loc_text)
        val services = testServices().apply { keepFixtureForecast() }
        val nav = BackStackNavigator(listOf(Dest.Home(), Dest.Onboarding(0)))
        compose.setContent { AtlasRoot(services, nav) }
        compose.settle(30_000)
        // the node carries the sentence whole whatever is drawn of it: what was laid out says whether it was cut
        val laid = ArrayList<TextLayoutResult>()
        compose.onNodeWithText(words).fetchSemanticsNode().config[SemanticsActions.GetTextLayoutResult].action?.invoke(laid)
        val text = laid.single()
        assertFalse(
            "cut after ${text.lineCount} lines: $words",
            text.hasVisualOverflow || (0 until text.lineCount).any { text.isLineEllipsized(it) },
        )
        repeat(4) { compose.waitForIdle(); Thread.sleep(120) }
        compose.settle()
        val shot = File(shotsDir, "mine_welcome_1_$language.png")
        compose.onRoot().captureRoboImage(shot.absolutePath)
        assertTrue(shot.isFile && shot.length() > 1000)
    }
}
