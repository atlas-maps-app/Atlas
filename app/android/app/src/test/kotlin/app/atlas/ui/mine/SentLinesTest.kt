package app.atlas.ui.mine

import app.atlas.R
import app.atlas.providers.BathingWaters
import app.atlas.providers.Wikipedia
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/**
 * What the Privacy screen says each source is sent ([sentLine]): a line chosen for every source it can list, from a
 * table with no default, as every host is held to a source's list (SourcesTruthTest). A source added without its line
 * fails here.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class SentLinesTest {
    @Test
    fun everySourceTheScreenCanListHasALineChosenForIt() {
        assertEquals("the table names every source of SourcesModel.ALL and nothing else", SourcesModel.ALL.map { it.id }.sorted(), SENT.keys.sorted())
    }

    @Test
    fun wikipediaIsSentTheArticleNotAnAreaAndTheBathingWatersTheSpot() {
        assertEquals(R.string.mine_sent_article, SENT[Wikipedia.ID])
        assertEquals(R.string.mine_sent_bathing, SENT[BathingWaters.ID])
        assertNotEquals("the area is Overpass's line", R.string.mine_sent_area, SENT[Wikipedia.ID])
    }

    @Test
    fun eachLineIsWrittenInEveryLanguage() {
        val app = RuntimeEnvironment.getApplication()
        fun res(lang: String) = app.createConfigurationContext(
            android.content.res.Configuration(app.resources.configuration).apply { setLocale(java.util.Locale.forLanguageTag(lang)) },
        ).resources
        val en = res("en")
        for (lang in listOf("de", "fr", "nl")) {
            val r = res(lang)
            for ((id, line) in SENT) {
                val text = r.getString(line)
                assertTrue("$lang $id", text.isNotBlank())
                assertNotEquals("$lang $id: written in its own words", en.getString(line), text)
            }
        }
    }
}
