package app.atlas.search

import app.atlas.places.CompareOp
import app.atlas.places.TagFilter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

/**
 * A comparison typed in any script's digits is read (the reviewer, 17 November, finding 12): "capacity>٥" passed
 * Android's `\d` and threw from `toDouble` past the power parser, which catches only the filter's own refusal; on the
 * JVM it read as words. Now it is capacity over 5 on both, and no digit throws.
 */
class TypedNumbersTest {
    @Test
    fun aComparisonInArabicDigits() {
        val p = QueryParser.parse("capacity>٥", "en")
        assertEquals(listOf<Query>(Query.Tags(TagFilter.Compare("capacity", CompareOp.GT, 5.0))), p.steps)
        assertTrue(p.unknown.toString(), p.unknown.isEmpty())
    }

    @Test
    fun noDigitThrows() {
        for (cp in 0..Character.MAX_CODE_POINT) {
            if (Character.getType(cp) != Character.DECIMAL_DIGIT_NUMBER.toInt()) continue
            val d = String(Character.toChars(cp))
            for (text in listOf("capacity>$d", "maxheight<$d.$d m", "height<$d'$d\"", "$d$d.$d, $d.$d")) {
                try { QueryParser.parse(text, "en") } catch (e: Exception) { fail("U+%04X '$text': $e".format(cp)) }
            }
        }
    }

    /**
     * Search's G7: a floor typed below the ground is below it. The words drop a minus outside a word, so "toilets level
     * -1" found the first floor and its chip said "level 1"; it is now the floors below the ground, as "basement" is,
     * and its chip says "level -1". "level 1" and a hyphen between two words ("floor-1") stay the first.
     */
    @Test
    fun aFloorTypedBelowTheGroundIsBelowIt() {
        fun filters(text: String): List<TagFilter> {
            val out = ArrayList<TagFilter>()
            QueryParser.parse(text, "en").query.walk { if (it is Query.Tags) out += it.filter }
            return out
        }
        val below = TagFilter.Compare("level", CompareOp.LT, 0.0)
        for (text in listOf("toilets level -1", "toilets floor -2", "toilets basement")) assertTrue("$text: ${filters(text)}", below in filters(text))
        for (text in listOf("toilets level 1", "toilets floor-1")) assertTrue("$text: ${filters(text)}", TagFilter.Equals("level", "1") in filters(text))
        // the chip says the floor as typed, its minus too
        fun chip(text: String) = QueryParser.parse(text, "en").chips.single { it.kind == ChipKind.PROPERTY }.label
        assertEquals("level -1", chip("toilets level -1"))
        assertEquals("floor -2", chip("toilets floor -2"))
        assertEquals("basement", chip("toilets basement"))
        assertEquals("level 1", chip("toilets level 1"))
    }
}
