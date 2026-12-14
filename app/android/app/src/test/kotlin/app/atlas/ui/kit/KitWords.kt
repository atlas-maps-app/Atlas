package app.atlas.ui.kit

import android.content.res.Configuration
import android.content.res.Resources
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.robolectric.RuntimeEnvironment
import java.io.File
import java.util.Locale

/** The kit's words for its wait pieces' tests: the app's resources in a language, and the four languages' files alike. */
internal object KitWords {
    val languages = listOf("en", "nl", "de", "fr")

    /** The app's resources as a phone set to [language] reads them. */
    fun res(language: String): Resources {
        val app = RuntimeEnvironment.getApplication()
        val config = Configuration(app.resources.configuration).apply { setLocale(Locale.forLanguageTag(language)) }
        return app.createConfigurationContext(config).resources
    }

    /**
     * Every string of [file] (`strings_kit_….xml`) is in English, Dutch, German and French, each one its own words
     * (none left empty), with the same placeholders in each language.
     */
    fun assertInFourLanguages(file: String) {
        val names = Regex("""<string name="([a-z0-9_]+)"[^>]*>(.*?)</string>""", RegexOption.DOT_MATCHES_ALL)
        val holes = Regex("""%\d\$[sd]""")
        val byLanguage = languages.associateWith { lang ->
            val f = File("src/main/res/${if (lang == "en") "values" else "values-$lang"}/$file")
            assertTrue("$f is missing", f.isFile)
            names.findAll(f.readText()).associate { it.groupValues[1] to it.groupValues[2] }
        }
        val english = byLanguage.getValue("en")
        assertTrue("$file holds no string", english.isNotEmpty())
        for ((lang, strings) in byLanguage) {
            assertEquals("$file in $lang: the same strings as in English", english.keys, strings.keys)
            for ((name, text) in strings) {
                assertTrue("$name in $lang is empty", text.isNotBlank())
                assertEquals("$name in $lang: the placeholders", holes.findAll(english.getValue(name)).map { it.value }.toSet(), holes.findAll(text).map { it.value }.toSet())
            }
        }
    }
}
