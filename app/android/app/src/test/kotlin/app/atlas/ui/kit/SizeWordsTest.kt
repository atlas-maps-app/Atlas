package app.atlas.ui.kit

import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** K5: a size in words, with "at least" where it is a guess, in the four languages. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class SizeWordsTest {
    private val nb = " "

    @Test
    fun aSizeAsTheScreensSayIt() {
        val en = KitWords.res("en")
        assertEquals("999${nb}B", SizeWords.of(en, 999))
        assertEquals("2${nb}kB", SizeWords.of(en, 1_001))
        assertEquals("640${nb}MB", SizeWords.of(en, 640_000_000))
        assertEquals("1.9${nb}GB", SizeWords.of(en, 1_940_000_000))
        // never "1000 MB"
        assertEquals("1.0${nb}GB", SizeWords.of(en, 999_600_000))
        assertEquals("999${nb}MB", SizeWords.of(en, 999_400_000))
        assertEquals("0${nb}B", SizeWords.of(en, -5))
    }

    @Test
    fun aGuessSaysAtLeast() {
        assertEquals("at least 640${nb}MB", SizeWords.of(KitWords.res("en"), 640_000_000, guess = true))
        assertEquals("minstens 1,9${nb}GB", SizeWords.of(KitWords.res("nl"), 1_940_000_000, guess = true))
        assertEquals("mindestens 12${nb}MB", SizeWords.of(KitWords.res("de"), 12_000_000, guess = true))
        assertEquals("au moins 1,9${nb}Go", SizeWords.of(KitWords.res("fr"), 1_940_000_000, guess = true))
        assertEquals("640${nb}Mo", SizeWords.of(KitWords.res("fr"), 640_000_000))
    }

    /** Never "1000 kB": from just over 999 kB (999 500 bytes among them), 1 MB. */
    @Test
    fun noThousandOfAUnit() {
        val en = KitWords.res("en")
        assertEquals("999${nb}kB", SizeWords.of(en, 999_000))
        assertEquals("1${nb}MB", SizeWords.of(en, 999_001))
        assertEquals("1${nb}MB", SizeWords.of(en, 999_500))
        assertEquals("1${nb}MB", SizeWords.of(en, 999_999))
        assertEquals("1${nb}MB", SizeWords.of(en, 1_000_000))
    }

    /** A guess is a lower bound, and rounds down so that "at least" stays true: "at least 12 MB" for 12.6 MB. */
    @Test
    fun aLowerBoundRoundsDown() {
        val en = KitWords.res("en")
        assertEquals("at least 12${nb}MB", SizeWords.of(en, 12_600_000, guess = true))
        assertEquals("a size, rounded", "13${nb}MB", SizeWords.of(en, 12_600_000))
        assertEquals("at least 1${nb}kB", SizeWords.of(en, 1_999, guess = true))
        assertEquals("at least 999${nb}kB", SizeWords.of(en, 999_999, guess = true))
        assertEquals("at least 999${nb}MB", SizeWords.of(en, 999_600_000, guess = true))
        assertEquals("at least 1.9${nb}GB", SizeWords.of(en, 1_990_000_000, guess = true))
        assertEquals("au moins 1,9${nb}Go", SizeWords.of(KitWords.res("fr"), 1_990_000_000, guess = true))
    }

    @Test
    fun theWordsAreInFourLanguages() = KitWords.assertInFourLanguages("strings_kit_size.xml")
}
