package app.atlas.ui.kit

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Text
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.unit.dp
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/** K4: TalkBack hears a wait's state and its progress at milestones, a bar's range and a failure's error. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class SpokenTest {
    @get:Rule
    val compose = createComposeRule()

    @Test
    fun progressIsSpokenEveryQuarterAndTenSecondsApart() {
        var s = Milestones.next(null, 0f, 0)
        assertEquals(0, s.percent)
        s = Milestones.next(s, 0.3f, 5_000)
        assertEquals("only 5 s after the last", 0, s.percent)
        s = Milestones.next(s, 0.31f, 12_000)
        assertEquals(25, s.percent)
        assertEquals(12_000L, s.atMs)
        s = Milestones.next(s, 0.49f, 30_000)
        assertEquals("not a quarter further", 25, s.percent)
        s = Milestones.next(s, 0.8f, 31_000)
        assertEquals(75, s.percent)
        s = Milestones.next(s, 0.9f, 35_000)
        assertEquals(75, s.percent)
        // a card opened on a job half done takes that as said, and speaks only what comes after
        assertEquals(50, Milestones.next(null, 0.6f, 0).percent)
        assertEquals(50, Milestones.next(Milestones.next(null, 0.6f, 0), 0.7f, 20_000).percent)
    }

    @Test
    fun theSpokenLineInFourLanguages() {
        assertEquals("Downloading Utrecht", spokenWords(KitWords.res("en"), "Downloading Utrecht", 0))
        assertEquals("Downloading Utrecht, 50 percent", spokenWords(KitWords.res("en"), "Downloading Utrecht", 50))
        assertEquals("Utrecht downloaden, 25 procent", spokenWords(KitWords.res("nl"), "Utrecht downloaden", 25))
        assertEquals("Utrecht wird geladen, 75 Prozent", spokenWords(KitWords.res("de"), "Utrecht wird geladen", 75))
        assertEquals("Téléchargement d’Utrecht, 50 pour cent", spokenWords(KitWords.res("fr"), "Téléchargement d’Utrecht", 50))
        KitWords.assertInFourLanguages("strings_kit_spoken.xml")
    }

    @Test
    fun theStatusLineChangesAtMilestonesOnly() {
        var t = 0L
        var f by mutableFloatStateOf(0f)
        compose.setContent {
            val percent = rememberSpokenPercent(f, clock = { t })
            Text("Utrecht", Modifier.clearAndSetSemantics { spokenStatus(spokenWords(KitWords.res("en"), "Downloading Utrecht", percent)) })
        }
        fun heard() = compose.onNodeWithText("Downloading", substring = true).fetchSemanticsNode().config[SemanticsProperties.Text].joinToString { it.text }
        compose.waitForIdle()
        assertEquals("Downloading Utrecht", heard())
        t = 4_000; f = 0.27f
        compose.waitForIdle()
        assertEquals("Downloading Utrecht", heard())
        t = 11_000; f = 0.28f
        compose.waitForIdle()
        assertEquals("Downloading Utrecht, 25 percent", heard())
        t = 13_000; f = 0.52f
        compose.waitForIdle()
        assertEquals("Downloading Utrecht, 25 percent", heard())
        t = 22_000; f = 0.53f
        compose.waitForIdle()
        assertEquals("Downloading Utrecht, 50 percent", heard())
    }

    @Test
    fun aBarCarriesItsRangeAndAWaitWithoutOneIsIndeterminate() {
        var share by mutableStateOf<Float?>(0.42f)
        compose.setContent { Box(Modifier.size(100.dp, 8.dp).testTag("bar").progressRange(share)) }
        assertEquals(ProgressBarRangeInfo(0.42f, 0f..1f), compose.onNodeWithTag("bar").fetchSemanticsNode().config[SemanticsProperties.ProgressBarRangeInfo])
        share = null
        compose.waitForIdle()
        assertEquals(ProgressBarRangeInfo.Indeterminate, compose.onNodeWithTag("bar").fetchSemanticsNode().config[SemanticsProperties.ProgressBarRangeInfo])
    }
}
