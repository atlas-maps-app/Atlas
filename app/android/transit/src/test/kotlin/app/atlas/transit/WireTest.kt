package app.atlas.transit

import java.io.File
import java.lang.reflect.Modifier
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The two sides have the same numbers: [Wire] is held to `abi/include/atlas_transit.h` name by name (the Rust side
 * holds itself to the header in its own test), and an [Answer] is read from its numbers whole or not at all.
 */
class WireTest {
    /** Every `#define ATLAS_TRANSIT_<NAME> <number>` of the header, by its name without the prefix. */
    private fun header(): Map<String, Int> {
        val file = File(System.getProperty("atlas.transit.header") ?: error("atlas.transit.header names no header"))
        val define = Regex("""^#define ATLAS_TRANSIT_(\w+)[ \t]+(.+?)[ \t]*(?:/\*.*)?$""")
        return file.readLines().mapNotNull { define.find(it) }.associate { it.groupValues[1] to number(it.groupValues[2]) }
    }

    /** A number as the header writes it: 23, (-1), or (-2147483647 - 1), which C needs for the least of them. */
    private fun number(text: String): Int {
        val inner = text.trim().removeSurrounding("(", ")").trim()
        Regex("""(-?\d+)\s*-\s*(\d+)""").matchEntire(inner)?.let { return Math.subtractExact(it.groupValues[1].toInt(), it.groupValues[2].toInt()) }
        return inner.toIntOrNull() ?: error("the header has a number this test cannot read: $text")
    }

    @Test
    fun everyNumberOfTheHeaderIsThisSidesAndThisSideHasNoOther() {
        val header = header()
        val ours = Wire::class.java.declaredFields
            .filter { Modifier.isStatic(it.modifiers) && it.type == Int::class.javaPrimitiveType }
            .associate { it.name to it.getInt(null) }
        // (the header is read: its first numbers and its last are there)
        assertEquals(3, header["ABI"])
        assertEquals(Int.MIN_VALUE, header["NO_DAY"])
        assertEquals(-2, header["DESTINATION"])
        assertTrue("the header has ${header.size} numbers", header.size > 150)
        assertEquals("names the header has and this side lacks", emptySet<String>(), header.keys - ours.keys)
        assertEquals("names this side has and the header lacks", emptySet<String>(), ours.keys - header.keys)
        assertEquals(header.toSortedMap(), ours.toSortedMap())
    }

    @Test
    fun theLibraryIsOfThisSidesInterface() {
        Host.library()
        assertEquals(Wire.ABI, Native.abi())
    }

    @Test
    fun aLibraryThatDoesNotLoadIsSaidAndNothingIsThrown() {
        val missing = Library()
        val said = missing.load("/no/such/folder/libatlastransit_host.so")
        assertNotNull(said)
        assertTrue(said, said!!.startsWith("the planner's library did not load"))
        // the same answer every time after, with no second try
        assertEquals(said, missing.load("/no/such/folder/libatlastransit_host.so"))
        val opened = Timetable.open(Host.data("tiny").path, Bounds.PLANNERS_OWN, missing)
        assertNull(opened.opened)
        assertEquals(Why.NO_LIBRARY, (opened as Opened.Refused).why)
        assertEquals(said, opened.said)
    }

    @Test
    fun anAnswerIsReadWholeOrNotAtAll() {
        val t = Host.open(Host.data("edges"))
        t.use {
            with(Host) {
                val q = Query(Place.Stop(t.stopById("WA")), Place.Stop(t.stopById("WZ")), day = 0, time = hm(7, 55)).numbers(t.bounds)
                val numbers = t.plan(q.query, null, null, null)!!
                val answer = Answer.of(numbers)!!
                assertEquals(1, answer.journeys.size)
                assertEquals(3, answer.journeys[0].legs.size)
                assertEquals(numbers.size, Wire.A_HEAD + Wire.J_HEAD + 3 * Wire.L_LEN)
                // cut anywhere, longer by a number, or with a count that says more than is there: no answer
                for (n in 0 until numbers.size) assertNull("cut to $n numbers", Answer.of(numbers.copyOf(n)))
                assertNull(Answer.of(numbers + 0))
                assertNull(Answer.of(numbers.copyOf().also { it[Wire.A_JOURNEYS] = 2 }))
                assertNull(Answer.of(numbers.copyOf().also { it[Wire.A_JOURNEYS] = -1 }))
                assertNull(Answer.of(numbers.copyOf().also { it[Wire.A_HEAD + Wire.J_LEGS] = 4 }))
                assertNull(Answer.of(numbers.copyOf().also { it[Wire.A_HEAD + Wire.J_LEGS] = Int.MAX_VALUE }))
                assertNull(Answer.of(numbers.copyOf().also { it[Wire.A_HEAD + Wire.J_HEAD + Wire.L_KIND] = 2 }))
                // what an answer lacks is of three kinds, read apart; a bit that is none of them is no answer's
                fun cut(bits: Int) = Answer.of(numbers.copyOf().also { it[Wire.A_CUT_SHORT] = bits })
                assertEquals(listOf(0, false, false, false), cut(0)!!.let { listOf(it.cutBy, it.cutShort, it.stopped, it.outside) })
                assertEquals(listOf(0, false, false, true), cut(Wire.CUT_OUTSIDE)!!.let { listOf(it.cutBy, it.cutShort, it.stopped, it.outside) })
                assertEquals(listOf(0, false, true, false), cut(Wire.CUT_STOPPED)!!.let { listOf(it.cutBy, it.cutShort, it.stopped, it.outside) })
                for (cap in listOf(Wire.CUT_STEPS, Wire.CUT_LABELS, Wire.CUT_MOMENTS, Wire.CUT_BAG, Wire.CUT_OPTIONS, Wire.CUT_PLACE, Wire.CUT_DAYS, Wire.CUT_CHEAPER)) {
                    assertEquals(listOf(cap, true, false, false), cut(cap)!!.let { listOf(it.cutBy, it.cutShort, it.stopped, it.outside) })
                    assertEquals(cap, cap and Wire.CUT_CAPS)
                }
                val all = Wire.CUT_CAPS or Wire.CUT_STOPPED or Wire.CUT_OUTSIDE
                assertEquals(listOf(Wire.CUT_CAPS, true, true, true), cut(all)!!.let { listOf(it.cutBy, it.cutShort, it.stopped, it.outside) })
                assertEquals(0, Wire.CUT_CAPS and (Wire.CUT_STOPPED or Wire.CUT_OUTSIDE))
                assertNull(cut(all + 1))
                assertNull(cut(Int.MIN_VALUE))
                // and the answer of a plan stopped before it began: stopped, and nothing else
                val unbegun = Answer.of(Answer.stoppedUnbegun())!!
                assertTrue(unbegun.stopped && !unbegun.cutShort && !unbegun.outside && unbegun.journeys.isEmpty() && unbegun.stepsK == 0)
            }
        }
    }
}
