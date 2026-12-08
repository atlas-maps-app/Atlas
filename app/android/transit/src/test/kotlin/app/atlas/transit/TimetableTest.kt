package app.atlas.transit

import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference
import kotlin.concurrent.thread
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The façade against the host build of the library an app loads: what crosses JNI is what the C program gets
 * (`abi/tests/host.expected`), what the glue owes a timetable's file and its names (batch 6, I11), and what
 * [Timetable] says of threads, of a close and of its bounds.
 */
class TimetableTest {
    private fun clock(seconds: Int): String = "%02d:%02d".format(seconds / 3600, seconds / 60 % 60)

    /**
     * Waits for what another thread is about to do, and not for ever: a façade in which it never comes (plans that
     * take no turns have none waiting) is a test that fails, not one that never ends. Says whether it came.
     */
    private fun came(seconds: Int = 20, what: () -> Boolean): Boolean {
        val until = System.nanoTime() + seconds * 1_000_000_000L
        while (!what()) {
            if (System.nanoTime() > until) return false
            Thread.onSpinWait()
        }
        return true
    }

    private fun Timetable.spot(stop: Int): String = when (stop) {
        Wire.ORIGIN -> "the origin"
        Wire.DESTINATION -> "the destination"
        else -> text(Wire.T_STOP_NAME, stop)
    }

    /** A plan's result in the C program's words (`abi/tests/host.c`, `plan`). */
    private fun Timetable.said(what: String, planned: Planned): String {
        val out = StringBuilder("$what: ")
        val answer = when (planned) {
            is Planned.Refused -> return out.append("no answer: ").append(
                when (planned.why) {
                    NoAnswer.UNREADABLE -> "the query cannot be read"
                    NoAnswer.BUSY -> "busy"
                    else -> "${planned.why}, ${planned.said}"
                },
            ).append('\n').toString()
            is Planned.Answered -> planned.answer
        }
        out.append("${answer.journeys.size} journey(s)")
        if (answer.cutShort) out.append(", cut short")
        if (answer.outside) out.append(", and the days asked about pass the file's")
        out.append('\n')
        for (j in answer.journeys) {
            out.append("  ${clock(j.depart)} to ${clock(j.arrive)}, ${j.rides} ride(s), ${j.walking} s on foot, cost ${j.penalty}\n")
            for (l in j.legs) {
                out.append("    ${clock(l.depart)} ${spot(l.from)} ")
                when (l) {
                    is Leg.Ride -> {
                        out.append(
                            "ride to ${clock(l.arrive)} ${spot(l.to)}: trip ${text(Wire.T_TRIP_ID, l.trip)} of line " +
                                "${text(Wire.T_LINE_ID, number(Wire.N_ROUTE_LINE, l.route))} to \"${text(Wire.T_ROUTE_HEADSIGN, l.route, l.board)}\"\n",
                        )
                        // (a ride's numbers by the timetable's own: its trip is of its route, it gets on and off at
                        // the places along the route that are its stops, when the trip leaves and arrives there)
                        assertEquals(l.route, number(Wire.N_TRIP_ROUTE, l.trip))
                        assertEquals(l.from, number(Wire.N_ROUTE_STOP, l.route, l.board))
                        assertEquals(l.to, number(Wire.N_ROUTE_STOP, l.route, l.alight))
                        assertEquals(l.depart, number(Wire.N_TRIP_LEAVES, l.trip, l.board) + 86_400 * l.day)
                        assertEquals(l.arrive, number(Wire.N_TRIP_ARRIVES, l.trip, l.alight) + 86_400 * l.day)
                    }
                    is Leg.Walk -> out.append("walk to ${clock(l.arrive)} ${spot(l.to)}\n")
                }
            }
            assertEquals(j.legs.count { it is Leg.Ride }, j.rides)
            assertEquals(j.legs.filterIsInstance<Leg.Walk>().sumOf { it.arrive - it.depart }, j.walking)
            assertEquals(j.legs.first().depart, j.depart)
            assertEquals(j.legs.last().arrive, j.arrive)
        }
        return out.toString()
    }

    /**
     * The façade says of the hand-written feed, line for line, what the C program says of it (`abi/tests/host.c`,
     * whose words `abi/check.sh` holds to `host.expected`): the same files refused for the same reasons, the same
     * numbers and names, and the same journeys to the same questions, asked here as an app asks them. So the
     * arrays that [Query] writes, the glue's copies and [Answer]'s reading are the header's. (What the C program
     * tries beside each plan, room a number short and no timetable, is its own: the glue gives the room the
     * library asks for, and [afterACloseEveryFunctionAnswersAsForNothing] has the timetable that is none.)
     */
    @Test
    fun theFacadeSaysWhatTheCProgramSays() {
        Host.library()
        val expected = File(System.getProperty("atlas.transit.expected") ?: error("atlas.transit.expected names no file")).readText()
        val file = Host.data("edges")
        val bytes = file.readBytes()
        val dir = Host.scratch("says")
        val said = StringBuilder()
        said.append("the interface: ${Native.abi()}, and the header's: ${Wire.ABI}\n")
        val thirty = File(dir, "thirty.tt").apply { writeBytes("no timetable, whatever it says".toByteArray(Charsets.US_ASCII)) }
        assertEquals(30L, thirty.length())
        said.append("thirty bytes of something else: ${Host.opening(thirty)}\n")
        val half = File(dir, "half.tt").apply { writeBytes(bytes.copyOf(bytes.size / 2)) }
        said.append("half the file: ${Host.opening(half)}\n")
        said.append("the file, held to a hundred bytes of memory: ${Host.opening(file, Bounds(labels = -1, stepsK = -1, memoryMost = 100))}\n")
        said.append("the file: ${Host.opening(file)}\n")
        val t = Host.open(file)
        with(Host) {
            said.append("from ${t.firstDay}, ${t.days} days, ${t.stops} stops, ${t.lines} lines, ${t.trips} trips; ${t.meta("timezone")}\n")
            said.append(
                "27 March 2027 is day ${t.dayOf(20270327)}, 30 February is ${if (t.dayOf(20270230) == null) "no day" else "a day"}, " +
                    "day 3 is ${t.number(Wire.N_DATE_OF, 3)}\n",
            )
            // Wacht: the bus from C waits for the bus that is in at B
            val wacht = Query(Place.Stop(t.stopById("WA")), Place.Stop(t.stopById("WZ")), day = 0, time = hm(7, 55))
            said.append(t.said("Wacht at 07:55", t.plan(wacht)))
            val needed = wacht.numbers(t.bounds).query.copyOf(Wire.Q_NEEDED)
            said.append(t.said("Wacht at 07:55, by the eight numbers a query needs", t.planned(needed, null, null, null)))
            said.append(t.said("Wacht arriving by 08:29", t.plan(wacht.copy(time = hm(8, 29), arriveBy = true))))
            // Lijn: the bus that waits, avoided by forty minutes, and the next one that costs nothing
            val lijn = Query(
                Place.Stop(t.stopById("NA")), Place.Stop(t.stopById("NZ")), day = 0, time = hm(7, 55),
                wishes = listOf(Wish(What.Trip(t.tripById("N2a")), How.AVOID, 2400)),
            )
            said.append(t.said("Lijn at 07:55, the 08:11 avoided by forty minutes", t.plan(lijn)))
            said.append(t.said("the same, one option", t.plan(lijn.copy(options = 1))))
            val sent = lijn.numbers(t.bounds)
            val wish = sent.wishes!!
            assertEquals(Wire.W_HEAD + 1, wish.size)
            said.append(t.said("the same, the wish cut off", t.planned(sent.query, null, null, wish.copyOf(Wire.W_HEAD))))
            said.append(t.said("the same, a wish of no known kind", t.planned(sent.query, null, null, wish.copyOf().also { it[0] = 99 })))
            // Lopen: between two points, the walk all the way and the bus
            val (a, z) = t.stopById("PA") to t.stopById("PZ")
            val lopen = Query(
                Place.Point(t.number(Wire.N_STOP_LAT, a), t.number(Wire.N_STOP_LON, a)),
                Place.Point(t.number(Wire.N_STOP_LAT, z), t.number(Wire.N_STOP_LON, z)), day = 0, time = hm(8, 0),
            )
            said.append(t.said("Lopen at 08:00, between two points", t.plan(lopen)))
        }
        t.close()
        said.append("closed\n")
        assertEquals(expected, said.toString())
    }

    /**
     * A name crosses as its bytes and Kotlin decodes them (I11): a character of four bytes in UTF-8, which
     * `NewStringUTF` does not take (and CheckJNI ends the app on), comes through whole. No feed of the tests has
     * one, so a stop of the hand-written feed is renamed in a copy of its file, byte for byte in place.
     */
    @Test
    fun aNameCrossesAsItsBytes() {
        val bytes = Host.data("edges").readBytes()
        val (old, new) = "Wacht A".toByteArray(Charsets.UTF_8) to "W\uD83D\uDE8B A".toByteArray(Charsets.UTF_8)
        assertEquals("a tram is four bytes, and the name as long as it was", old.size, new.size)
        val at = (0..bytes.size - old.size).first { i -> old.indices.all { bytes[i + it] == old[it] } }
        new.copyInto(bytes, at)
        val file = File(Host.scratch("names"), "edges.tt").apply { writeBytes(bytes) }
        Host.open(file).use { t ->
            with(Host) {
                val stop = t.stopById("WA")
                val name = t.text(Wire.T_STOP_NAME, stop)
                assertEquals("W\uD83D\uDE8B A", name)
                assertEquals(1, name.codePointCount(1, name.length - 2))
                // and what has no name has the empty one: a stop past the last, a kind of name nobody has
                assertEquals("", t.text(Wire.T_STOP_NAME, t.stops))
                assertEquals("", t.text(9999, stop))
                assertEquals("", t.meta("no such key"))
                assertEquals("", t.meta(""))
                assertEquals("", t.meta("k".repeat(5000)))
                assertEquals("Europe/Amsterdam", t.meta("timezone"))
            }
        }
    }

    /**
     * A timetable's bytes are native memory until it is closed (I11), and a new timetable replaces an old one by
     * a rename: the new file is written beside the old, the old timetable is closed, the new file renamed over
     * it and opened. And an open timetable is not harmed where the rename comes first: its bytes are the old
     * file's until it is closed, as the system keeps a mapped file that has lost its name.
     */
    @Test
    fun aTimetableIsReplacedByARename() {
        val dir = Host.scratch("rename")
        val path = File(dir, "country.tt")
        val beside = File(dir, "country.tt.new")
        fun replace(with: String) {
            Host.data(with).copyTo(beside, overwrite = true)
            Files.move(beside.toPath(), path.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        }
        with(Host) {
            Host.data("edges").copyTo(path)
            val old = Host.open(path)
            val wacht = Query(Place.Stop(old.stopById("WA")), Place.Stop(old.stopById("WZ")), day = 0, time = hm(7, 55))
            val before = old.plan(wacht).answered!!.journeys
            assertEquals(1, before.size)
            assertEquals(56, old.stops)
            // as an app does it: closed, renamed, opened
            old.close()
            replace("tiny")
            val tiny = Host.open(path)
            val stopsOfTiny = tiny.stops
            assertTrue("$stopsOfTiny stops", stopsOfTiny in 1..55)
            // and the rename before the close: the open timetable is the file it opened, to its last byte
            replace("edges")
            assertEquals(stopsOfTiny, tiny.stops)
            assertEquals((0 until stopsOfTiny).map { tiny.text(Wire.T_STOP_NAME, it) }, Host.open(Host.data("tiny")).use { t -> (0 until t.stops).map { t.text(Wire.T_STOP_NAME, it) } })
            tiny.close()
            Host.open(path).use { new ->
                assertEquals(56, new.stops)
                assertEquals(before, new.plan(wacht).answered!!.journeys)
            }
        }
    }

    /** Every reason of the header and of the glue has its name on this side, and a number nobody gives has none. */
    @Test
    fun everyReasonHasItsName() {
        val opened = mapOf(
            Native.NO_PATH to Why.NO_FILE, Native.NO_FILE to Why.NO_FILE, Native.NOT_MAPPED to Why.NOT_MAPPED, Native.NO_MEMORY to Why.NO_MEMORY,
            Wire.NOT_A_TIMETABLE to Why.NOT_A_TIMETABLE, Wire.BAD_VERSION to Why.BAD_VERSION, Wire.BAD_SECTION to Why.BAD_SECTION,
            Wire.BAD_RECORD to Why.BAD_RECORD, Wire.BAD_DAYS to Why.BAD_DAYS, Wire.TOO_LARGE to Why.TOO_LARGE,
        )
        assertEquals(listOf(-4, -3, -2, -1, 1, 2, 3, 4, 5, 6), opened.keys.sorted())
        for (code in -8..12) assertEquals("reason $code", opened[code] ?: Why.UNKNOWN, Why.of(code))
        val planned = mapOf(
            Wire.BUSY to NoAnswer.BUSY, Wire.UNREADABLE to NoAnswer.UNREADABLE, Wire.NO_TIMETABLE to NoAnswer.CLOSED,
            Native.NO_MEMORY_TO_PLAN to NoAnswer.NO_MEMORY,
        )
        assertEquals(listOf(-100, -4, -2, -1), planned.keys.sorted())
        // (no room is the glue's own fault, were it ever said: it gives the room the library asks for)
        for (code in -101..3) assertEquals("reason $code", planned[code] ?: NoAnswer.UNKNOWN, NoAnswer.of(code))
    }

    /** What is no file, or no timetable, is said by its reason, and nothing is thrown. */
    @Test
    fun aFileThatIsNoTimetableIsSaid() {
        Host.library()
        val dir = Host.scratch("refused")
        fun why(path: String, bounds: Bounds = Bounds.PLANNERS_OWN): Why = (Timetable.open(path, bounds) as Opened.Refused).why
        assertEquals(Why.NO_FILE, why(""))
        assertEquals(Why.NO_FILE, why(File(dir, "nothing-here.tt").path))
        assertEquals(Why.NO_FILE, why("x".repeat(5000)))
        assertEquals(Why.NO_FILE, why("a\u0000b"))
        assertEquals(Why.NOT_MAPPED, why(dir.path))
        assertEquals(Why.NOT_MAPPED, why(File(dir, "empty.tt").apply { writeBytes(ByteArray(0)) }.path))
        assertEquals(Why.NOT_A_TIMETABLE, why(File(dir, "other.tt").apply { writeText("something else, as long as a header is: " + "x".repeat(200)) }.path))
        assertEquals(Why.TOO_LARGE, why(Host.data("utrecht-20261117").path, Bounds(labels = -1, stepsK = -1, memoryMost = 100)))
        // a path that is not ASCII is its bytes in UTF-8, as Android has every path (asked where this JVM writes
        // file names so too: one started in another encoding would write the file under another name)
        if ("UTF-8".equals(System.getProperty("sun.jnu.encoding"), ignoreCase = true)) {
            val named = File(dir, "dienstregeling-\u00e9\uD83D\uDE8B.tt")
            Host.data("tiny").copyTo(named)
            Host.open(named).use { assertTrue(it.stops > 0) }
        }
    }

    /**
     * A path that names a pipe is no timetable, and opening it does not wait. Opened as a file is, a pipe that
     * nobody writes to keeps the call for good (the system waits for a writer before it lets anyone ask what the
     * path names), and with the call the thread that opens.
     */
    @Test
    fun aPipeIsNoTimetableAndOpeningItDoesNotWait() {
        Host.library()
        val pipe = File(Host.scratch("pipe"), "a-pipe.tt")
        pipe.delete()
        assertEquals("mkfifo", 0, ProcessBuilder("mkfifo", pipe.path).inheritIO().start().waitFor())
        val why = AtomicReference<Why?>()
        val opening = Thread { why.set((Timetable.open(pipe.path, Bounds.PLANNERS_OWN) as? Opened.Refused)?.why) }
        opening.isDaemon = true
        opening.start()
        val back = came(10) { !opening.isAlive }
        // (a writer lets an open that waits return: no thread of this test stays in the system's call)
        if (!back) RandomAccessFile(pipe, "rw").use { opening.join(10_000) }
        pipe.delete()
        assertTrue("the open of a pipe had not returned after ten seconds", back)
        assertEquals(Why.NOT_MAPPED, why.get())
    }

    /**
     * This side builds no query that the library refuses whole for a number of its own. A wish's seconds, a walk's
     * seconds and a circle's radius below 0 are taken as 0, the nearest inside, as every number outside its bounds
     * is: the answer is that of 0. (The library refuses each of the three; they came from here as they were, and a
     * slider that read -1 left the whole question unanswered.) More wishes than the library takes are refused
     * here, with the count: planned without some of its wishes, a question would get another question's answer.
     */
    @Test
    fun numbersBelowZeroAreTakenAsZeroAndTooManyWishesAreRefused() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                val (wa, wz) = t.stopById("WA") to t.stopById("WZ")
                val wacht = Query(Place.Stop(wa), Place.Stop(wz), day = 0, time = hm(7, 55))
                val plain = t.plan(wacht).answered!!
                assertTrue(plain.journeys.isNotEmpty())
                fun same(what: String, asked: Query, zero: Query): Answer {
                    val got = t.plan(asked)
                    assertTrue("$what: ${(got as? Planned.Refused)?.said}", got is Planned.Answered)
                    assertEquals(what, t.plan(zero).answered!!.journeys, got.answered!!.journeys)
                    return got.answered!!
                }
                for (below in listOf(-1, -86_400, Int.MIN_VALUE)) {
                    for (how in listOf(How.AVOID, How.PREFER, How.NEVER)) {
                        fun wished(seconds: Int) = wacht.copy(wishes = listOf(Wish(What.Mode(3), how, seconds), Wish(What.NoBicycles, How.AVOID, 60)))
                        same("a wish's seconds $below, $how", wished(below), wished(0))
                    }
                    fun walked(seconds: Int) = wacht.copy(from = Place.Walks(listOf(Walk(wa, seconds))), to = Place.Walks(listOf(Walk(wz, seconds))))
                    assertTrue(same("a walk's seconds $below", walked(below), walked(0)).journeys.isNotEmpty())
                    // (a circle of no radius about the stop asked for is that stop: closed, there is no journey)
                    val (lat, lon) = t.number(Wire.N_STOP_LAT, wz) to t.number(Wire.N_STOP_LON, wz)
                    fun circled(radius: Int) = wacht.copy(wishes = listOf(Wish(What.Circle(lat, lon, radius), How.NEVER)))
                    assertEquals(0, same("a circle's radius $below", circled(below), circled(0)).journeys.size)
                }
                // the most wishes are planned; one more is not, and the count is said
                fun many(n: Int) = t.plan(wacht.copy(wishes = List(n) { Wish(What.NoBicycles, How.AVOID, 1) }))
                assertEquals(64, Wire.MAX_WISHES)
                assertEquals(plain.journeys.map { it.depart to it.arrive }, many(Wire.MAX_WISHES).answered!!.journeys.map { it.depart to it.arrive })
                val more = many(Wire.MAX_WISHES + 1) as Planned.Refused
                assertEquals(NoAnswer.UNREADABLE to "65 wishes: 64 at the most", more.why to more.said)
            }
        }
    }

    /**
     * Nothing is thrown where memory is short. Asked for the answer's array or a name's bytes with its heap full,
     * the JVM throws an OutOfMemoryError, and so may this side as it makes the query's numbers or the answer's
     * lists: a plan then has no answer and says why ([NoAnswer.NO_MEMORY]), a name is empty, and the timetable
     * goes on. The next plan and the next name are whole, and a word to stop finds no plan left to wait for. And an
     * answer whose count of journeys its numbers could not hold is no answer, said before a list is made for
     * that many.
     */
    @Test
    fun noMemoryIsSaidAndNothingIsThrown() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                val wacht = Query(Place.Stop(t.stopById("WA")), Place.Stop(t.stopById("WZ")), day = 0, time = hm(7, 55))
                val whole = t.plan(wacht).answered!!
                assertTrue(whole.journeys.isNotEmpty())
                t.beforeTheCall = {
                    t.beforeTheCall = null
                    throw OutOfMemoryError("Java heap space")
                }
                val refused = t.plan(wacht)
                assertNull(t.beforeTheCall)
                assertEquals(NoAnswer.NO_MEMORY, (refused as Planned.Refused).why)
                assertEquals("reason ${Native.NO_MEMORY_TO_PLAN}", refused.said)
                t.stop()
                assertEquals(whole.journeys, t.plan(wacht).answered!!.journeys)
                // this side's own memory, as it reads the query's wishes to make their numbers
                val wishes = object : AbstractList<Wish>() {
                    override val size: Int get() = throw OutOfMemoryError("Java heap space")
                    override fun get(index: Int): Wish = throw OutOfMemoryError("Java heap space")
                }
                val unmade = t.plan(wacht.copy(wishes = wishes)) as Planned.Refused
                assertEquals(NoAnswer.NO_MEMORY to "no memory: Java heap space", unmade.why to unmade.said)
                assertEquals(whole.journeys, t.plan(wacht).answered!!.journeys)
                // a name and a line of the file's description: empty, and whole the next time
                val wa = t.stopById("WA")
                val (name, zone) = t.text(Wire.T_STOP_NAME, wa) to t.meta("timezone")
                assertTrue("$name, $zone", name.isNotEmpty() && zone.isNotEmpty())
                for (read in listOf({ t.text(Wire.T_STOP_NAME, wa) }, { t.meta("timezone") })) {
                    val whole = read()
                    t.beforeAName = {
                        t.beforeAName = null
                        throw OutOfMemoryError("Java heap space")
                    }
                    assertEquals("", read())
                    assertNull(t.beforeAName)
                    assertEquals(whole, read())
                }
                assertEquals(name to zone, t.text(Wire.T_STOP_NAME, wa) to t.meta("timezone"))
            }
        }
        assertNull(Answer.of(IntArray(8).also { it[0] = Int.MAX_VALUE }))
        assertNull(Answer.of(IntArray(Wire.A_HEAD + Wire.J_HEAD).also { it[Wire.A_JOURNEYS] = 2 }))
    }

    /**
     * A question that cannot be read is refused as that and nothing is planned; a question that finds nothing
     * has an answer, with no journey; and one that asks past the file's days says so.
     */
    @Test
    fun noAnswerSaysWhy() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                val wacht = Query(Place.Stop(t.stopById("WA")), Place.Stop(t.stopById("WZ")), day = 0, time = hm(7, 55))
                fun refused(q: Query): NoAnswer? = (t.plan(q) as? Planned.Refused)?.why
                assertNull(refused(wacht))
                assertEquals(NoAnswer.UNREADABLE, refused(wacht.copy(time = -1)))
                assertNull(refused(wacht.copy(time = Wire.MAX_QUERY_TIME)))
                assertEquals(NoAnswer.UNREADABLE, refused(wacht.copy(time = Wire.MAX_QUERY_TIME + 1)))
                assertNull(refused(wacht.copy(window = Wire.MAX_WINDOW)))
                assertEquals(NoAnswer.UNREADABLE, refused(wacht.copy(window = Wire.MAX_WINDOW + 1)))
                assertEquals("reason ${Wire.UNREADABLE}", (t.plan(wacht.copy(time = -1)) as Planned.Refused).said)
                // too long a query is another header's
                val numbers = wacht.numbers(t.bounds).query
                assertEquals(NoAnswer.UNREADABLE, (t.planned(numbers + 0, null, null, null) as Planned.Refused).why)
                assertEquals(NoAnswer.UNREADABLE, (t.planned(IntArray(0), null, null, null) as Planned.Refused).why)
                // an outline of more corners than this side hands over is not planned, wherever among the wishes
                // it stands; one of the most is
                fun ring(corners: Int) = Wish(What.Outline(List(corners) { Pair(520_000_000 + it, 50_000_000 + it % 7) }), How.NEVER)
                assertEquals(4096, What.Outline.MOST_CORNERS)
                assertNull(refused(wacht.copy(wishes = listOf(ring(What.Outline.MOST_CORNERS)))))
                assertEquals(NoAnswer.UNREADABLE, refused(wacht.copy(wishes = listOf(ring(What.Outline.MOST_CORNERS + 1)))))
                val longer = t.plan(wacht.copy(wishes = listOf(Wish(What.NoBicycles, How.NEVER), ring(3), ring(5000))))
                assertEquals("an outline of 5000 corners: 4096 at the most", (longer as Planned.Refused).said)
                // every other number outside its bounds is taken as the nearest inside: an answer
                assertNull(refused(wacht.copy(maxRides = 1_000_000, options = 0, horizon = Int.MAX_VALUE, labels = 0, stepsK = Int.MAX_VALUE)))
                // nothing found is an answer: no journey from a stop to the one before it on a line one way
                val back = t.plan(wacht.copy(from = wacht.to, to = wacht.from, day = 1)).answered!!
                assertEquals(0, back.journeys.size)
                assertFalse(back.cutShort)
                // a day the file does not have: an answer, with no journey, that says so
                val late = t.plan(wacht.copy(day = t.days + 3)).answered!!
                assertTrue(late.outside)
                assertFalse(late.cutShort)
                assertEquals(0, late.cutBy)
                assertEquals(0, late.journeys.size)
                // and a day in the middle of the file's does not
                assertFalse(t.plan(wacht.copy(day = 1, horizon = 3600)).answered!!.outside)
            }
        }
    }

    /** A timetable's plans are held to its bounds where a query does not say, and a query's own say more. */
    @Test
    fun aPlanIsHeldToItsTimetablesBounds() {
        val file = Host.data("utrecht-20261117")
        val whole = Host.open(file).use { t -> t.plan(Host.aLongQuestion(t)).answered!! }
        assertEquals(0, whole.cutBy)
        // (the question takes more than the fewest labels and steps a plan may be held to, and fewer labels than a phone's)
        assertTrue("${whole.labels} labels, ${whole.stepsK},000 steps", whole.labels in Wire.MIN_LABELS + 1..Bounds.PHONE.labels && whole.stepsK > 4 * Wire.MIN_STEPS_K)
        Host.open(file, Bounds(labels = Wire.MIN_LABELS, stepsK = -1, memoryMost = 0)).use { t ->
            val q = Host.aLongQuestion(t)
            val few = t.plan(q).answered!!
            assertEquals(Wire.CUT_LABELS, few.cutBy and Wire.CUT_LABELS)
            assertTrue("${few.labels} labels", few.labels <= Wire.MIN_LABELS)
            assertEquals(whole.journeys, t.plan(q.copy(labels = Wire.MAX_LABELS)).answered!!.journeys)
        }
        Host.open(file, Bounds(labels = -1, stepsK = Wire.MIN_STEPS_K, memoryMost = 0)).use { t ->
            val q = Host.aLongQuestion(t)
            val short = t.plan(q).answered!!
            assertEquals(Wire.CUT_STEPS, short.cutBy and Wire.CUT_STEPS)
            assertTrue("${short.stepsK},000 steps of ${whole.stepsK},000", short.stepsK >= Wire.MIN_STEPS_K && short.stepsK < whole.stepsK)
            assertEquals(whole.journeys, t.plan(q.copy(stepsK = Wire.MAX_STEPS_K)).answered!!.journeys)
        }
        // a phone's bounds open a town's file and answer its long question whole
        Host.open(file, Bounds.PHONE).use { t ->
            val phone = t.plan(Host.aLongQuestion(t)).answered!!
            assertEquals(0, phone.cutBy)
            assertEquals(whole.journeys, phone.journeys)
            // and the working memory is given back between plans, and made again
            assertTrue(t.trim())
            assertEquals(whole.journeys, t.plan(Host.aLongQuestion(t)).answered!!.journeys)
        }
    }

    /**
     * A query's numbers are at the header's places, each field at its own; what is left out is -1, the planner's
     * own, but for the labels and the steps, which are the timetable's bounds.
     */
    @Test
    fun aQuerysNumbersAreAtTheirPlaces() {
        val q = Query(
            Place.Stop(31), Place.Point(32, 33), day = 2, time = 34, arriveBy = true, window = 35, maxRides = 4, reachM = 36, walkMmS = 37,
            changeS = 38, rules = false, weigh = true, options = 39, departures = 40, horizon = 41, whole = true, bag = 5, labels = 42, stepsK = 43,
        ).numbers(Bounds(labels = 51, stepsK = 52, memoryMost = 53))
        val expected = IntArray(Wire.Q_LEN)
        expected[Wire.Q_FROM] = Wire.P_STOP
        expected[Wire.Q_FROM + 1] = 31
        expected[Wire.Q_TO] = Wire.P_POINT
        expected[Wire.Q_TO + 1] = 32
        expected[Wire.Q_TO + 2] = 33
        expected[Wire.Q_DAY] = 2
        expected[Wire.Q_TIME] = 34
        expected[Wire.Q_WINDOW] = 35
        expected[Wire.Q_ARRIVE_BY] = 1
        expected[Wire.Q_MAX_RIDES] = 4
        expected[Wire.Q_REACH_M] = 36
        expected[Wire.Q_WALK_MM_S] = 37
        expected[Wire.Q_CHANGE_S] = 38
        expected[Wire.Q_RULES] = 0
        expected[Wire.Q_WEIGH] = 1
        expected[Wire.Q_OPTIONS] = 39
        expected[Wire.Q_DEPARTURES] = 40
        expected[Wire.Q_HORIZON] = 41
        expected[Wire.Q_WHOLE] = 1
        expected[Wire.Q_BAG] = 5
        expected[Wire.Q_LABELS] = 42
        expected[Wire.Q_STEPS_K] = 43
        assertEquals(expected.toList(), q.query.toList())
        assertNull(q.fromWalks)
        assertNull(q.toWalks)
        assertNull(q.wishes)
        val plain = Query(Place.Station(7), Place.Walks(listOf(Walk(8, 90), Walk(9, 120))), day = 0, time = 1).numbers(Bounds(labels = 51, stepsK = 52, memoryMost = 53))
        val own = IntArray(Wire.Q_LEN) { -1 }
        intArrayOf(Wire.P_STATION, 7, 0, Wire.P_WALKS, 0, 0, 0, 1).copyInto(own)
        own[Wire.Q_ARRIVE_BY] = 0
        own[Wire.Q_LABELS] = 51
        own[Wire.Q_STEPS_K] = 52
        assertEquals(own.toList(), plain.query.toList())
        assertNull(plain.fromWalks)
        assertEquals(listOf(8, 90, 9, 120), plain.toWalks!!.toList())
        // a wish: what, how, seconds, how many numbers follow, and those; a kind's name is its bytes in UTF-8
        val wishes = Query(
            Place.Stop(0), Place.Stop(1), day = 0, time = 0,
            wishes = listOf(Wish(What.Kind("Intercit\u00e9"), How.AVOID, 60), Wish(What.NoBicycles, How.NEVER), Wish(What.Stop(5, passing = true), How.PREFER, 30)),
        ).numbers(Bounds.PLANNERS_OWN).wishes!!
        assertEquals(
            listOf(Wire.W_KIND, Wire.H_AVOID, 60, 10) + listOf('I', 'n', 't', 'e', 'r', 'c', 'i', 't').map { it.code } + listOf(0xC3, 0xA9) +
                listOf(Wire.W_NO_BICYCLES, Wire.H_NEVER, 0, 0) + listOf(Wire.W_STOP, Wire.H_PREFER, 30, 2, 5, 1),
            wishes.toList(),
        )
    }

    /**
     * A wish of each kind names what it says, through the façade's own types to the planner and back: on the
     * hand-written feed's island Lijn (a bus from A to B, a walk to C, a bus to Z), a wish against the stop where
     * the rider gets off is the same wish as a circle, a box and an outline around that stop, and none of the
     * four when it lies elsewhere (the same numbers with latitude and longitude changed about); a line, an
     * operator, a kind of vehicle and a trip are the ones the journey rides; and what a use costs is in the
     * journey's cost, avoided or preferred. On Utrecht's day: the kind of train or bus as the feed names it, and
     * the four wishes that carry no number.
     */
    @Test
    fun aWishOfEachKindNamesWhatItSays() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                val (a, b, z) = Triple(t.stopById("NA"), t.stopById("NB"), t.stopById("NZ"))
                val lijn = Query(Place.Stop(a), Place.Stop(z), day = 0, time = hm(7, 55), window = 3600)
                val plain = t.plan(lijn).answered!!.journeys
                assertTrue("${plain.size} journeys", plain.size >= 2)
                fun rides(j: Journey): List<Leg.Ride> = j.legs.filterIsInstance<Leg.Ride>()
                fun lineOf(r: Leg.Ride): Int = t.number(Wire.N_ROUTE_LINE, r.route)
                val first = rides(plain[0])[0]
                assertEquals(b, first.to)
                val line = lineOf(first)
                fun with(how: How, seconds: Int, vararg what: What): List<Journey> =
                    t.plan(lijn.copy(wishes = what.map { Wish(it, how, seconds) })).answered!!.journeys
                val (lat, lon) = t.number(Wire.N_STOP_LAT, b) to t.number(Wire.N_STOP_LON, b)
                val d = 300 // (1e-7 degree: some 3 m)
                val square = { y: Int, x: Int -> listOf(y - d to x - d, y - d to x + d, y + d to x + d, y + d to x - d) }
                // the stop where every journey gets off the first bus
                val closed = with(How.NEVER, 0, What.Stop(b))
                assertTrue(closed != plain && closed.none { j -> j.legs.any { it.from == b || it.to == b } })
                assertEquals(closed, with(How.NEVER, 0, What.Circle(lat, lon, 5)))
                assertEquals(closed, with(How.NEVER, 0, What.Box(lat - d, lon - d, lat + d, lon + d)))
                assertEquals(closed, with(How.NEVER, 0, What.Outline(square(lat, lon))))
                // and elsewhere: nothing of the island is named
                assertEquals(plain, with(How.NEVER, 0, What.Stop(t.stopById("WA"))))
                assertEquals(plain, with(How.NEVER, 0, What.Circle(lon, lat, 5)))
                assertEquals(plain, with(How.NEVER, 0, What.Box(lon - d, lat - d, lon + d, lat + d)))
                assertEquals(plain, with(How.NEVER, 0, What.Outline(square(lon, lat))))
                assertEquals(plain, with(How.NEVER, 0, What.Circle(lat, lon + 100 * d, 5)))
                // the line, the operator, the kind of vehicle and the trip it rides
                val unlined = with(How.NEVER, 0, What.Line(line))
                assertTrue(unlined != plain && unlined.none { j -> rides(j).any { lineOf(it) == line } })
                assertEquals(plain, with(How.NEVER, 0, What.Line(t.number(Wire.N_ROUTE_LINE, t.number(Wire.N_TRIP_ROUTE, t.tripById("W1a"))))))
                assertTrue(with(How.NEVER, 0, What.Operator(t.number(Wire.N_LINE_OPERATOR, line))).all { it.rides == 0 })
                assertEquals(plain, with(How.NEVER, 0, What.Operator(t.number(Wire.N_OPERATORS))))
                assertEquals(3, t.number(Wire.N_LINE_TYPE, line))
                assertTrue(with(How.NEVER, 0, What.Mode(3)).all { it.rides == 0 })
                assertEquals(plain, with(How.NEVER, 0, What.Mode(2)))
                val untripped = with(How.NEVER, 0, What.Trip(first.trip))
                assertTrue(untripped != plain && untripped.isNotEmpty() && untripped.none { j -> rides(j).any { it.trip == first.trip } })
                assertEquals(plain, with(How.NEVER, 0, What.Trip(t.tripById("W1a"))))
                // what a use costs: avoided, each ride on the line; preferred, each ride on another
                val avoided = with(How.AVOID, 300, What.Line(line))
                assertTrue(avoided.isNotEmpty())
                for (j in avoided) assertEquals(300 * rides(j).count { lineOf(it) == line }, j.penalty)
                val preferred = with(How.PREFER, 420, What.Line(line))
                assertTrue(preferred.isNotEmpty() && preferred.any { it.penalty > 0 })
                for (j in preferred) assertEquals(420 * rides(j).count { lineOf(it) != line }, j.penalty)
            }
        }
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t).copy(wishes = emptyList())
            val plain = t.plan(q).answered!!.journeys
            fun trips(journeys: List<Journey>): List<Int> = journeys.flatMap { j -> j.legs.filterIsInstance<Leg.Ride>().map { it.trip } }
            fun never(what: What): List<Int> = trips(t.plan(q.copy(wishes = listOf(Wish(what, How.NEVER)))).answered!!.journeys)
            // a kind as the feed names it: the kind most of the plain answer's rides are of
            val kind = trips(plain).map { t.text(Wire.T_TRIP_KIND, it) }.filter { it.isNotEmpty() }.groupingBy { it }.eachCount().maxByOrNull { it.value }!!.key
            assertTrue(never(What.Kind(kind)).none { t.text(Wire.T_TRIP_KIND, it) == kind })
            assertEquals(trips(plain), never(What.Kind(kind.dropLast(1))))
            val costs = t.plan(q.copy(wishes = listOf(Wish(What.Kind(kind), How.AVOID, 77)))).answered!!.journeys
            assertTrue(costs.any { it.penalty > 0 })
            for (j in costs) assertEquals(77 * trips(listOf(j)).count { t.text(Wire.T_TRIP_KIND, it) == kind }, j.penalty)
            // the four that carry no number: no ride on a vehicle the wish is against, by the feed's own word of it
            // (2: not possible, 0: the feed does not say), and at least one of the four changes this answer
            val four = listOf(
                Triple(What.NoWheelchair, Wire.N_TRIP_WHEELCHAIR, 2), Triple(What.WheelchairUnknown, Wire.N_TRIP_WHEELCHAIR, 0),
                Triple(What.NoBicycles, Wire.N_TRIP_BICYCLES, 2), Triple(What.BicyclesUnknown, Wire.N_TRIP_BICYCLES, 0),
            )
            var told = 0
            for ((what, number, against) in four) {
                val left = never(what)
                assertTrue("$what", left.none { t.number(number, it) == against })
                if (trips(plain).any { t.number(number, it) == against }) told++
            }
            println("of the four wishes without a number, $told are against a ride of the plain answer")
            assertTrue("$told", told >= 1)
        }
    }

    /**
     * A place of each kind is what it says: the stops whoever knows the streets found, with the seconds on foot
     * to each, begin and end the journey with those walks; and a station is any of its stops.
     */
    @Test
    fun aPlaceOfEachKindIsWhatItSays() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                val (a, z) = t.stopById("NA") to t.stopById("NZ")
                val plain = t.plan(Query(Place.Stop(a), Place.Stop(z), day = 0, time = hm(7, 55))).answered!!.journeys.single()
                val walked = t.plan(Query(Place.Walks(listOf(Walk(a, 300))), Place.Walks(listOf(Walk(z, 240))), day = 0, time = hm(7, 50))).answered!!.journeys.single()
                assertEquals(plain.depart - 300, walked.depart)
                assertEquals(plain.arrive + 240, walked.arrive)
                assertEquals(plain.walking + 540, walked.walking)
                assertEquals(Leg.Walk(Wire.ORIGIN, a, plain.depart - 300, plain.depart), walked.legs.first())
                assertEquals(Leg.Walk(z, Wire.DESTINATION, plain.arrive, plain.arrive + 240), walked.legs.last())
                assertEquals(plain.legs, walked.legs.drop(1).dropLast(1))
                // a walk to a stop the file does not have is left out: nowhere to begin
                assertEquals(0, t.plan(Query(Place.Walks(listOf(Walk(t.stops, 300))), Place.Stop(z), day = 0, time = hm(7, 50))).answered!!.journeys.size)
            }
        }
        Host.open(Host.data("utrecht-20261117")).use { t ->
            // a station with platforms that routes call at, and a stop far from it in the list
            val served = with(Host) { t.served() }
            val station = served.map { t.number(Wire.N_STOP_STATION, it) }.filter { it != Wire.NONE }.groupingBy { it }.eachCount().maxByOrNull { it.value }!!
            assertTrue("a station of ${station.value} stops", station.value >= 2)
            val far = served.last { t.number(Wire.N_STOP_STATION, it) != station.key }
            val q = Query(Place.Station(station.key), Place.Stop(far), day = 0, time = Host.hm(8, 0), window = 3600)
            val journeys = t.plan(q).answered!!.journeys
            assertTrue(journeys.isNotEmpty())
            // each begins at a stop of the station, or a walk from one; and more than one of its stops is begun at
            val begun = journeys.map { j -> j.legs.first().let { if (it.from == Wire.ORIGIN) it.to else it.from } }
            assertTrue(begun.all { t.number(Wire.N_STOP_STATION, it) == station.key })
            // and from one of its stops alone no journey leaves sooner than from the station at the same moment
            val single = t.plan(q.copy(from = Place.Stop(begun[0]), window = 0)).answered!!.journeys
            val whole = t.plan(q.copy(window = 0)).answered!!.journeys
            assertTrue(whole.isNotEmpty() && single.isNotEmpty() && whole[0].arrive <= single[0].arrive)
        }
    }

    /**
     * A ride says its trip's own service day, and its times are seconds of the asked day: the asked day for most
     * rides, the day after for the morning's bus when the night is ridden through, and the day before for a trip
     * that left before midnight and is under way after it.
     */
    @Test
    fun aRideSaysItsTripsOwnDay() {
        Host.open(Host.data("edges")).use { t ->
            with(Host) {
                fun rides(q: Query) = t.plan(q).answered!!.journeys.map { j -> j.legs.filterIsInstance<Leg.Ride>() }
                // asked at 22:50 with tonight's bus avoided: tonight's, and the morning's, of the next service day
                val (oa, oz) = t.stopById("OA") to t.stopById("OZ")
                val (tonight, morning) = t.tripById("O1a") to t.tripById("O1b")
                val night = rides(Query(Place.Stop(oa), Place.Stop(oz), day = 0, time = hm(22, 50), weigh = false, wishes = listOf(Wish(What.Trip(tonight), How.AVOID, 600))))
                assertEquals(listOf(listOf(tonight to 0), listOf(morning to 1)), night.map { j -> j.map { it.trip to it.day } })
                val after = night[1].single()
                assertEquals(hm(30, 0) to hm(30, 20), after.depart to after.arrive)
                assertEquals(hm(6, 0), t.number(Wire.N_TRIP_LEAVES, after.trip, after.board))
                // the same bus asked about on its own day: its day still, at its own 06:00
                val own = rides(Query(Place.Stop(oa), Place.Stop(oz), day = 1, time = hm(5, 50))).first().single()
                assertEquals(Triple(morning, 1, hm(6, 0)), Triple(own.trip, own.day, own.depart))
                // a trip of the day before that leaves at its 25:10, asked about at 01:00: the day before the asked one
                val late = rides(Query(Place.Stop(t.stopById("LB")), Place.Stop(t.stopById("LZ")), day = 1, time = hm(1, 0))).first().single()
                assertEquals(Triple(t.tripById("L3a"), 0, hm(1, 10)), Triple(late.trip, late.day, late.depart))
                assertEquals(hm(25, 10), t.number(Wire.N_TRIP_LEAVES, late.trip, late.board))
                // the night the clock goes forward a day begins 23 hours after the one before: a ride of the next day
                // is at the asked day's 28:40 with its own 05:40
                val changed = rides(Query(Place.Stop(t.stopById("KA")), Place.Stop(t.stopById("KZ")), day = 1, time = hm(28, 0))).single()
                assertEquals(listOf(t.tripById("K1a") to 1, t.tripById("K2b") to 2), changed.map { it.trip to it.day })
                assertEquals(hm(28, 40) to hm(5, 40), changed[1].depart to t.number(Wire.N_TRIP_LEAVES, changed[1].trip, changed[1].board))
            }
        }
    }

    /**
     * [Timetable.stop] ends the plan under way from another thread: its answer says so, by that alone, and the
     * plan after it is whole. A stop with no plan under way stops nothing. Each plan's call counts as in the
     * library when its first word is said, and no sooner: the hook runs a moment before the library has the call,
     * and a word said in that moment is lost there and said again. So what ends the forty is the library's own
     * stop, and the fewest steps are a begun plan's.
     */
    @Test
    fun aPlanIsStoppedFromAnotherThread() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            assertTrue("${whole.journeys.size} journeys, ${whole.stepsK},000 steps", whole.journeys.size > 1 && whole.cutBy == 0 && whole.stepsK > 100)
            t.stop()
            assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
            var stopped = 0
            var fewest = Int.MAX_VALUE
            // Until forty plans were stopped. Whether a word comes before a plan of some milliseconds has ended is
            // the clock's: here nearly every one does, and a machine that keeps this thread from running for a
            // plan's whole time, again and again, takes more rounds (six hundred at the most) and fails nothing.
            var rounds = 0
            // The first word is said once the plan's call counts as in the library, and no sooner. Said between
            // the call's first line and that moment it is that plan's too, which then does not begin: an answer
            // that says stopped, of no steps, whatever the library does with a word (other tests hold that a
            // plan so stopped plans nothing). Forty of those were forty plans stopped here, and the fewest steps
            // were theirs: a stop that told the library nothing passed.
            val entered = AtomicReference(CountDownLatch(0))
            t.beforeTheCall = { entered.get().countDown() }
            while (stopped < 40 && rounds < 600) {
                rounds++
                var got: Planned? = null
                val inTheLibrary = CountDownLatch(1)
                entered.set(inTheLibrary)
                val planning = thread { got = t.plan(q) }
                assertTrue("round $rounds: the plan's call reached the library", inTheLibrary.await(20, TimeUnit.SECONDS))
                while (planning.isAlive) {
                    t.stop()
                    Thread.onSpinWait()
                }
                planning.join()
                val answer = got!!.answered!!
                if (!answer.stopped) {
                    assertEquals(0, answer.cutBy)
                    assertEquals(whole.journeys, answer.journeys) // (done before the word came)
                } else {
                    // stopped is said by itself: no cap was met, and the answer is not "cut short"
                    assertTrue(answer.cutBy == 0 && !answer.cutShort && !answer.outside)
                    assertTrue("${answer.stepsK},000 steps", answer.stepsK <= whole.stepsK && answer.journeys.size <= whole.journeys.size)
                    stopped++
                    fewest = minOf(fewest, answer.stepsK)
                }
                assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
            }
            t.beforeTheCall = null
            println("$rounds plans of ${whole.stepsK},000 steps told to stop from another thread once they were in the library: $stopped stopped, the soonest after $fewest,000 steps")
            assertTrue("of $rounds plans $stopped were stopped, the soonest after $fewest,000 of ${whole.stepsK},000 steps", stopped >= 40 && fewest * 4 < whole.stepsK)
        }
    }

    /**
     * A word to stop is for every plan whose call was made before it, and is never lost. The plan that waits its
     * turn does not begin. The plan whose call is on its way into the library is told until that call has returned:
     * the library hears the word only from its call's first line on, and a word said a moment before that is lost
     * there. A plan whose call is made after the word runs whole.
     */
    @Test
    fun aStopIsForEveryPlanWhoseCallWasMadeAndIsNeverLost() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            assertTrue("${whole.journeys.size} journeys, ${whole.stepsK},000 steps", whole.journeys.size > 1 && whole.cutBy == 0 && !whole.stopped && whole.stepsK > 100)
            // The plan that is held and then told again is one that takes long: the word after the lost one is said
            // a millisecond later, and finds a plan of some hundred milliseconds under way on any machine. (Told
            // again within a plan of ten milliseconds, it came in time whenever nothing else kept this thread.)
            val long = Host.aVeryLongQuestion(t)
            val wholeLong = t.plan(long).answered!!
            assertTrue(
                "the very long question: ${wholeLong.stepsK},000 steps, where the long one takes ${whole.stepsK},000",
                wholeLong.journeys == whole.journeys && wholeLong.cutBy == 0 && !wholeLong.stopped && wholeLong.stepsK > 20 * whole.stepsK,
            )
            var stoppedUnderWay = 0
            val rounds = 20
            repeat(rounds) { round ->
                // The first plan is held where its call counts as in the library and is not there yet, until a
                // second plan waits its turn and the word to stop has been said once: to a library with no call.
                val said = t.wordsSaid.get()
                val heard = AtomicBoolean(true)
                t.beforeTheCall = {
                    t.beforeTheCall = null // (the hold is for the first plan alone)
                    heard.set(came(5) { t.waiting && t.wordsSaid.get() != said })
                }
                var first: Planned? = null
                var second: Planned? = null
                val a = thread { first = t.plan(long) }
                val held = came { t.beforeTheCall == null }
                val b = thread { second = t.plan(q) }
                val waited = held && came { t.waiting }
                t.stop()
                a.join()
                b.join()
                assertTrue(
                    "round $round: the first plan came to its call ($held), the second waited its turn behind it ($waited), and the word to stop was said meanwhile (${heard.get()})",
                    held && waited && heard.get(),
                )
                val (one, two) = first!!.answered!! to second!!.answered!!
                // the plan that waited never began: stopped, and nothing done
                assertTrue(
                    "round $round: the plan that waited its turn took ${two.stepsK},000 steps and has ${two.journeys.size} journeys",
                    two.stopped && two.stepsK == 0 && two.searches == 0 && two.journeys.isEmpty() && two.cutBy == 0,
                )
                // the first was told again once it was in the library, and stopped there (or had ended by then)
                if (one.stopped) {
                    stoppedUnderWay++
                    assertTrue("round $round: ${one.stepsK},000 steps", one.stepsK < wholeLong.stepsK && one.cutBy == 0)
                } else {
                    assertEquals(whole.journeys, one.journeys)
                }
                // and a plan whose call is made after the word runs whole
                val after = t.plan(q).answered!!
                assertFalse(after.stopped)
                assertEquals(whole.journeys, after.journeys)
            }
            println("$rounds plans of ${wholeLong.stepsK},000 steps whose first word to stop was lost: $stoppedUnderWay stopped by a later one")
            // every one: a plan that ran whole behind the word said again took its hundreds of milliseconds with
            // the stopping thread kept from one more word all that time, which no load on a machine does
            assertEquals("of $rounds plans whose first word was lost, those stopped by a later one", rounds, stoppedUnderWay)
        }
    }

    /**
     * A word to stop is for a plan from the first line of its call: while this side still reads the query and
     * makes its numbers, too (a list of wishes with long outlines takes a while, and a thread may be kept from it
     * for longer). The plan is held as it first reads its wishes, the word is said (to a timetable with no plan in
     * the library: it returns at once), and the plan let go: it does not begin. (The count of words was read after
     * the numbers were made: that plan ran whole behind the stop that was meant for it.)
     */
    @Test
    fun aStopSaidWhileAPlansNumbersAreMadeIsThatPlans() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            assertTrue(whole.journeys.size > 1 && !whole.stopped)
            repeat(5) { round ->
                val (reading, said) = CountDownLatch(1) to CountDownLatch(1)
                var waited = true
                val held = object : AbstractList<Wish>() {
                    override val size: Int
                        get() {
                            reading.countDown()
                            waited = said.await(20, TimeUnit.SECONDS) && waited
                            return q.wishes.size
                        }

                    override fun get(index: Int): Wish = q.wishes[index]
                }
                var first: Planned? = null
                val a = thread { first = t.plan(q.copy(wishes = held)) }
                val came = reading.await(20, TimeUnit.SECONDS)
                t.stop()
                said.countDown()
                a.join()
                assertTrue("round $round: the plan came to read its wishes ($came) and was held until the word was said ($waited)", came && waited)
                val one = first!!.answered!!
                assertTrue(
                    "round $round: a plan told to stop while its numbers were made took ${one.stepsK},000 steps and has ${one.journeys.size} journeys",
                    one.stopped && one.stepsK == 0 && one.searches == 0 && one.journeys.isEmpty() && one.cutBy == 0,
                )
                // and a plan whose call is made after the word runs whole
                assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
            }
        }
    }

    /**
     * A plan on its way into the library is told for as long as it is on that way, however long, and the stop
     * does not return meanwhile. The plan is held where its call counts as in the library and is not there yet (a
     * thread kept from running there for longer than a word takes to be said again). A stop is said from another
     * thread: five words later it says them still and has not returned; in the last round a second's words later,
     * by the stop's own pace, and one more (1,001, read from [Timetable.SAID_AGAIN_AFTER_NS]: with a hundred,
     * typed here, a stop that gave up after 150 words passed). Then the plan is let go: a word reaches it in the
     * library and it ends, the stop returns, and the plan's thread is over within the ten seconds it is given.
     * (The other tests let the plan go at the first word, a millisecond before the second: a stop that gave up
     * after two words passed them all, and would leave such a plan to run whole behind it. What this holds is
     * "for a second and longer": a stop that gave up after more words than that passes, and no test holds "for
     * ever".) That the stop returns no sooner than the plan's call is not held here: this sees the plan's thread
     * end, some time after the stop, and not its call return. A stop that took the plan for back while it was on
     * its way in fails [aStopIsForEveryPlanWhoseCallWasMadeAndIsNeverLost], where every one of twenty long plans
     * must be stopped.
     */
    @Test
    fun aStopSaysItsWordForAsLongAsAPlanIsOnItsWayIn() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            var stoppedInTheLibrary = 0
            val aSecondsWords = (1_000_000_000L / Timetable.SAID_AGAIN_AFTER_NS).toInt()
            assertTrue("$aSecondsWords words a second", aSecondsWords >= 500)
            repeat(10) { round ->
                val said = t.wordsSaid.get()
                val go = CountDownLatch(1)
                t.beforeTheCall = {
                    t.beforeTheCall = null
                    go.await(90, TimeUnit.SECONDS)
                }
                var first: Planned? = null
                val a = thread { first = t.plan(q) }
                val held = came { t.beforeTheCall == null }
                val stopper = thread { t.stop() }
                // five words (in the last round a second's and one more), each lost on a library that has no call
                // yet; and the stop goes on (one that has returned is waited for no longer: it says no more)
                val words = if (round == 9) aSecondsWords + 1 else 5
                came(60) { t.wordsSaid.get() >= said + words || !stopper.isAlive }
                val five = t.wordsSaid.get() >= said + words
                val waits = stopper.isAlive && a.isAlive
                go.countDown()
                stopper.join()
                // the stop has returned, and the plan's thread ends soon (not "only then": see above)
                val ended = came(10) { !a.isAlive }
                a.join()
                assertTrue(
                    "round $round: the plan was held on its way ($held), $words words were said meanwhile ($five) with the stop still waiting ($waits), " +
                        "and once the stop returned the plan was over ($ended)",
                    held && five && waits && ended,
                )
                val one = first!!.answered!!
                if (one.stopped) {
                    stoppedInTheLibrary++
                    assertTrue("round $round: ${one.stepsK},000 steps", one.stepsK < whole.stepsK && one.cutBy == 0)
                } else {
                    assertEquals(whole.journeys, one.journeys)
                }
                assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
            }
            println("10 plans held on their way into the library for five words, the last for ${aSecondsWords + 1}: $stoppedInTheLibrary stopped by a later one")
        }
    }

    /**
     * A plan throws nothing where the gate has no memory for it, on its way in or out, and it is back all the
     * same. Taking the gate can need memory (a lock that must queue makes a place for its thread); the hook
     * stands for a gate that has none. On the way in the plan gives no answer and says why. On the way out it
     * gives its answer, and by the façade's books its call is back: the stop after it returns, the next plan is
     * whole, the close ends. (A plan said that it was back under the gate alone: one whose way out found no
     * memory there threw nothing, as its OutOfMemoryError became "no memory", and was in the library for good by
     * those books, so that the next stop said its word to it for ever and a close waited behind that stop.)
     */
    @Test
    fun aPlanThatFindsNoMemoryAtTheGateThrowsNothingAndIsBack() {
        val t = Host.open(Host.data("utrecht-20261117"))
        val q = Host.aLongQuestion(t)
        val whole = t.plan(q).answered!!
        // on its way in: the first time the gate is asked for
        val asked = AtomicInteger()
        t.atTheGate = { if (asked.incrementAndGet() == 1) throw OutOfMemoryError("no place before the gate") }
        val none = t.plan(q)
        assertEquals(NoAnswer.NO_MEMORY, (none as? Planned.Refused)?.why)
        assertEquals(1, asked.get())
        // on its way out: the second time (the first is the way in)
        asked.set(0)
        t.atTheGate = { if (asked.incrementAndGet() == 2) throw OutOfMemoryError("no place before the gate") }
        val out = t.plan(q)
        t.atTheGate = null
        assertEquals(2, asked.get())
        assertTrue("a plan whose way out found no memory at the gate gives its answer: ${(out as? Planned.Refused)?.said}", out is Planned.Answered)
        assertEquals(whole.journeys, out.answered!!.journeys)
        // and it is back: a stop has nobody to wait for, the next plan is whole, a close ends (the timetable is
        // left open where one of them does not: a close would wait behind the stop)
        val stopper = thread { t.stop() }
        assertTrue("the stop after such a plan returns", came(10) { !stopper.isAlive })
        assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
        val closer = thread { t.close() }
        assertTrue("and the close", came(10) { !closer.isAlive })
    }

    /**
     * A stop goes on where there is no memory for its waits, and throws nothing. A wait makes a place for its
     * thread; the hook stands for a machine that has none for it, every time. A plan of some hundred milliseconds
     * is held on its way into the library, where a word is lost. The stop says five words meanwhile and has not
     * returned, and it keeps its pace: the four pauses between them take what two take at the least. Let go, the
     * plan is stopped by a later word, the stop returns, and the next plan is whole. (The OutOfMemoryError came
     * out of the stop at its first wait: its word was counted and said to a library with no call, and the plan
     * ran whole behind it.)
     */
    @Test
    fun aStopThatFindsNoMemoryForItsWaitsSaysItsWordStill() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            val long = Host.aVeryLongQuestion(t)
            val wholeLong = t.plan(long).answered!!
            assertTrue(
                "the very long question: ${wholeLong.stepsK},000 steps, where the long one takes ${whole.stepsK},000",
                wholeLong.cutBy == 0 && !wholeLong.stopped && wholeLong.stepsK > 20 * whole.stepsK,
            )
            val said = t.wordsSaid.get()
            val waits = AtomicInteger()
            t.atAWait = {
                waits.incrementAndGet()
                throw OutOfMemoryError("no place to wait")
            }
            val go = CountDownLatch(1)
            t.beforeTheCall = {
                t.beforeTheCall = null
                go.await(90, TimeUnit.SECONDS)
            }
            val at = ConcurrentLinkedQueue<Long>()
            t.afterAWord = { at += System.nanoTime() }
            var first: Planned? = null
            val a = thread { first = t.plan(long) }
            val held = came { t.beforeTheCall == null }
            val thrown = AtomicReference<Throwable?>()
            val stopper = thread {
                try {
                    t.stop()
                } catch (e: Throwable) {
                    thrown.set(e)
                }
            }
            came(60) { t.wordsSaid.get() >= said + 5 || !stopper.isAlive }
            val five = t.wordsSaid.get() >= said + 5
            val still = stopper.isAlive && a.isAlive
            go.countDown()
            stopper.join()
            a.join()
            t.afterAWord = null
            t.atAWait = null
            assertNull("a stop that found no memory for a wait threw", thrown.get())
            assertTrue(
                "the plan was held on its way ($held), five words were said meanwhile ($five) with the stop still waiting ($still), " +
                    "and no wait had memory (${waits.get()} asked for)",
                held && five && still && waits.get() >= 5,
            )
            val times = at.toList()
            val fourPauses = times[4] - times[0]
            assertTrue("the four pauses between five words took ${fourPauses / 1000} µs", fourPauses >= 2 * Timetable.SAID_AGAIN_AFTER_NS)
            val one = first!!.answered!!
            assertTrue(
                "the plan that was held was stopped by a later word: ${one.stepsK},000 of ${wholeLong.stepsK},000 steps",
                one.stopped && one.cutBy == 0 && one.stepsK < wholeLong.stepsK,
            )
            assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
        }
    }

    /**
     * A close goes on where there is no memory for its waits, and throws nothing: it asks for the timetable
     * without a place in its line. A plan of some hundred milliseconds is held on its way into the library, where
     * it keeps the timetable, and another waits its turn. Three rounds of the close find no memory, and it has
     * not returned; and it keeps its pace (no more rounds than its pauses allow in the time it took, twice over).
     * Let go, the plan has its answer, the close returns, the plan that waited says closed, and the timetable is
     * closed. (The OutOfMemoryError came out of the close at its first wait, with the timetable marked as
     * closing, so that no plan began any more, and its file still mapped.)
     */
    @Test
    fun aCloseThatFindsNoMemoryForItsWaitsClosesStill() {
        val t = Host.open(Host.data("utrecht-20261117"))
        val q = Host.aLongQuestion(t)
        val long = Host.aVeryLongQuestion(t)
        val go = CountDownLatch(1)
        t.beforeTheCall = {
            t.beforeTheCall = null
            go.await(90, TimeUnit.SECONDS)
        }
        var first: Planned? = null
        var second: Planned? = null
        val a = thread { first = t.plan(long) }
        val held = came { t.beforeTheCall == null }
        val b = thread { second = t.plan(q) }
        val waited = came { t.waiting }
        val waits = AtomicInteger()
        t.atAWait = {
            waits.incrementAndGet()
            throw OutOfMemoryError("no place to wait")
        }
        val thrown = AtomicReference<Throwable?>()
        val began = System.nanoTime()
        val closer = thread {
            try {
                t.close()
            } catch (e: Throwable) {
                thrown.set(e)
            }
        }
        came(30) { waits.get() >= 3 || !closer.isAlive }
        val three = waits.get() >= 3
        val still = closer.isAlive
        go.countDown()
        val closed = came(30) { !closer.isAlive }
        val tookMs = (System.nanoTime() - began) / 1_000_000
        val rounds = waits.get()
        // (a close that did not end, or threw: the hook is taken away and the timetable closed, so that the two
        // plans end and the file is let go, before anything is said)
        t.atAWait = null
        closer.join()
        if (thrown.get() != null) t.close()
        a.join()
        b.join()
        assertNull("a close that found no memory for a wait threw", thrown.get())
        assertTrue(
            "the plan was held on its way ($held), a second waited its turn ($waited), three rounds of the close found no memory ($three) " +
                "with the close still waiting ($still), and it returned once the plan was let go ($closed): $rounds rounds in $tookMs ms",
            held && waited && three && still && closed && rounds <= tookMs / 10 + 2,
        )
        assertTrue("the plan under way has its answer: ${(first as? Planned.Refused)?.said}", first is Planned.Answered)
        assertEquals(NoAnswer.CLOSED, (second as? Planned.Refused)?.why)
        assertEquals(Wire.NONE, t.number(Wire.N_STOPS))
        assertEquals(NoAnswer.CLOSED, (t.plan(q) as? Planned.Refused)?.why)
    }

    /**
     * One plan at a time, and here a second waits: threads that plan the same question with nothing between them
     * each get the whole answer, never "busy"; numbers and names are read meanwhile, and are right; and the
     * working memory, asked back while a plan runs, is not given back and the plan is not harmed.
     */
    @Test
    fun plansTakeTurnsAndNamesAreReadMeanwhile() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            val names = (0 until t.stops).map { t.text(Wire.T_STOP_NAME, it) }
            val places = (0 until t.stops).map { t.number(Wire.N_STOP_LAT, it) }
            val wrong = ConcurrentLinkedQueue<String>()
            val planning = AtomicInteger(3)
            val read = AtomicInteger()
            val notGivenBack = AtomicInteger()
            val planners = (0 until 3).map {
                thread {
                    try {
                        repeat(8) {
                            when (val got = t.plan(q)) {
                                is Planned.Refused -> wrong += "a plan was refused: ${got.why}, ${got.said}"
                                is Planned.Answered -> if (got.answer.journeys != whole.journeys || got.answer.cutBy != 0) wrong += "an answer that is not the whole one"
                            }
                        }
                    } finally {
                        planning.decrementAndGet()
                    }
                }
            }
            val reader = thread {
                var stop = 0
                while (planning.get() > 0) {
                    if (t.text(Wire.T_STOP_NAME, stop) != names[stop] || t.number(Wire.N_STOP_LAT, stop) != places[stop]) wrong += "stop $stop read otherwise during a plan"
                    stop = (stop + 1) % names.size
                    read.incrementAndGet()
                    // (and the working memory is asked back all the while: while a plan runs it is not given)
                    if (stop % 16 == 0 && !t.trim()) notGivenBack.incrementAndGet()
                }
            }
            (planners + reader).forEach { it.join() }
            assertEquals(emptyList<String>(), wrong.toList())
            assertTrue("${read.get()} stops read during the plans", read.get() > 1000)
            assertTrue("the working memory was refused ${notGivenBack.get()} times during the plans", notGivenBack.get() > 100)
            assertTrue(t.trim())
            assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
        }
    }

    /**
     * The working memory is given back between plans and never in one: with a thread that asks it back without a
     * pause, every plan of three threads has its whole answer, none is refused (the library refuses a plan that
     * meets a giving back: here it waits its moment), and the memory was given back many times and refused many.
     */
    @Test
    fun theWorkingMemoryIsGivenBackBetweenPlansAndNeverInOne() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val served = with(Host) { t.served() }
            val q = Query(Place.Stop(served[served.size / 7]), Place.Stop(served[served.size * 5 / 7]), day = 0, time = Host.hm(8, 0))
            val whole = t.plan(q).answered!!
            assertTrue(whole.journeys.isNotEmpty() && whole.cutBy == 0)
            val wrong = ConcurrentLinkedQueue<String>()
            val planning = AtomicInteger(3)
            val (given, refused) = AtomicInteger() to AtomicInteger()
            val planners = (0 until 3).map {
                thread {
                    try {
                        repeat(400) {
                            when (val got = t.plan(q)) {
                                is Planned.Refused -> wrong += "a plan was refused: ${got.why}, ${got.said}"
                                is Planned.Answered -> if (got.answer.journeys != whole.journeys || got.answer.cutBy != 0) wrong += "an answer that is not the whole one"
                            }
                        }
                    } finally {
                        planning.decrementAndGet()
                    }
                }
            }
            val trimmer = thread {
                while (planning.get() > 0) (if (t.trim()) given else refused).incrementAndGet()
            }
            (planners + trimmer).forEach { it.join() }
            assertEquals(emptyList<String>(), wrong.toList().distinct())
            println("1,200 plans with the working memory asked back all the while: given back ${given.get()} times, refused ${refused.get()}")
            assertTrue("given back ${given.get()} times, refused ${refused.get()}", given.get() > 100 && refused.get() > 100)
        }
    }

    /**
     * [Timetable.close] ends the plan under way and returns once no call is in the library: of the plans a thread
     * makes one after another, those before the close are answered whole, at most one says it was stopped, and
     * every one after is refused as closed. A second close does nothing.
     */
    @Test
    fun aCloseEndsThePlanUnderWayAndWaits() {
        var ended = 0
        repeat(12) { round ->
            val t = Host.open(Host.data("utrecht-20261117"))
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            val got = ConcurrentLinkedQueue<Planned>()
            val closed = AtomicBoolean()
            val afterTheClose = AtomicInteger()
            val beginning = AtomicInteger()
            val planning = thread {
                // (far more plans than there is time for: without the close this would take minutes)
                repeat(2000) {
                    val before = closed.get()
                    beginning.incrementAndGet()
                    val planned = t.plan(q)
                    got += planned
                    if (before && planned is Planned.Answered) afterTheClose.incrementAndGet()
                }
            }
            while (got.size < 1 + round % 3) Thread.onSpinWait()
            // the close comes a moment after the next plan has begun, which takes milliseconds: it meets a plan
            val seen = beginning.get()
            while (beginning.get() == seen) Thread.onSpinWait()
            val moment = System.nanoTime() + 300_000
            while (System.nanoTime() < moment) Thread.onSpinWait()
            val began = System.nanoTime()
            t.close()
            closed.set(true)
            val took = (System.nanoTime() - began) / 1_000_000
            planning.join()
            val all = got.toList()
            assertEquals(2000, all.size)
            val answered = all.takeWhile { it is Planned.Answered }.map { it.answered!! }
            assertTrue("round $round: ${answered.size} answered", answered.size >= 1 + round % 3)
            assertTrue("round $round: a plan was answered after one was refused", all.drop(answered.size).all { it is Planned.Refused && it.why == NoAnswer.CLOSED })
            assertEquals("round $round: a plan begun after the close had returned was answered", 0, afterTheClose.get())
            assertTrue("round $round", answered.dropLast(1).all { it.cutBy == 0 && !it.stopped && it.journeys == whole.journeys })
            val last = answered.last()
            assertTrue("round $round: the last answer is cut by ${last.cutBy}", last.cutBy == 0)
            if (last.stopped) ended++
            // (a whole plan takes tens of milliseconds here; the close does not wait for the 2,000)
            assertTrue("round $round: the close took $took ms", took < 20_000)
            t.close()
            t.close()
        }
        // (a close that only waited for the plan to be done would never see a stopped answer; on a machine that
        // lets this thread wait a while at the wrong moment, a close may come between two plans)
        println("of 12 closes $ended ended the plan under way")
        assertTrue("of 12 closes $ended ended the plan under way", ended >= 6)
    }

    /**
     * A close that has begun lets no further plan begin, and is finished whoever interrupts it. Five threads ask
     * at once: one plans and four wait their turn. The close ends the one under way, and of the four none is
     * planned: each says the timetable is closed. All the while the closing thread is interrupted, which takes it
     * out of the line for the timetable again and again (the moment a plan that waited could slip in before it):
     * it closes all the same. And the interrupt is not the close's to keep: a thread that was interrupted when it
     * closed is interrupted still.
     */
    @Test
    fun aCloseBegunLetsNoPlanBeginWhoeverInterruptsIt() {
        Host.open(Host.data("edges")).let { t ->
            Thread.currentThread().interrupt()
            t.close()
            // (asking takes the word back, for the rest of this test)
            assertTrue("the close kept the interrupt for itself", Thread.interrupted())
            assertEquals(Wire.NONE, t.number(Wire.N_STOPS))
        }
        var met = 0
        repeat(12) { round ->
            val t = Host.open(Host.data("utrecht-20261117"))
            val q = Host.aLongQuestion(t)
            val got = ConcurrentLinkedQueue<Planned>()
            val asking = AtomicInteger()
            val planners = (0 until 5).map {
                thread {
                    asking.incrementAndGet()
                    got += t.plan(q)
                }
            }
            while (asking.get() < 5) Thread.onSpinWait()
            val storm = AtomicInteger()
            val closing = AtomicBoolean(true)
            val closer = thread {
                while (storm.get() == 0) Thread.onSpinWait()
                t.close()
            }
            val interrupters = (0 until 2).map {
                thread {
                    while (closing.get()) {
                        closer.interrupt()
                        storm.incrementAndGet()
                    }
                }
            }
            // (the close cannot finish while it is interrupted without a pause: the plans return, then it is let be)
            planners.forEach { it.join() }
            closing.set(false)
            interrupters.forEach { it.join() }
            closer.join()
            val all = got.toList()
            assertEquals(5, all.size)
            val answers = all.mapNotNull { it.answered }
            val stopped = answers.count { it.stopped }
            assertTrue("round $round: $stopped plans were under way when the close told them to stop", stopped <= 1)
            assertTrue("round $round", answers.all { it.cutBy == 0 })
            assertTrue("round $round", all.filterIsInstance<Planned.Refused>().all { it.why == NoAnswer.CLOSED })
            // closed it is: nothing answers, and the file may go
            assertEquals(Wire.NONE, t.number(Wire.N_STOPS))
            assertTrue(t.plan(q) is Planned.Refused)
            if (stopped == 1 && all.size - answers.size >= 1) met++
        }
        // (on a machine that lets the five plans go by before the close comes, a round holds nothing)
        println("of 12 closes interrupted all the while, $met ended a plan with others waiting")
        assertTrue("of 12 closes $met ended a plan with others waiting", met >= 6)
    }

    /**
     * A stop that is interrupted again and again lets the plan it waits for return, and ends when it has,
     * whoever interrupts and however often. A plan is held on its way into the library until a stop waits for it,
     * and let go: it is told, ends, and its call returns while the interrupts still come; then the stop returns,
     * its thread interrupted still.
     *
     * Interrupted before every one of its waits (the first six rounds: the stopping thread interrupts itself
     * after each word), a stop never waited at all, since a wait that finds its thread interrupted throws before
     * it lets go: the plan, back from the library, stood before what the stop held for as long as the interrupts
     * came, and with it every plan that waited its turn and any close. Two threads that interrupt without a pause
     * (the last six rounds) did not show that: an interrupt missed the moment often enough, and the plan was back
     * within milliseconds.
     *
     * What keeps that from happening now: a plan says that it is back without taking what the stop holds, and the
     * stop ends by its own look. This test fails where the plan says it under the gate. (For a while two more
     * things were done for such a stop, a fair gate and the gate given up between two words though the wait threw:
     * with the first they only shortened the others' wait by the plan's last milliseconds, and they are gone.)
     */
    @Test
    fun aStopInterruptedAllTheWhileLetsItsPlanReturn() {
        Host.open(Host.data("utrecht-20261117")).use { t ->
            val q = Host.aLongQuestion(t)
            val whole = t.plan(q).answered!!
            var slowest = 0L
            repeat(12) { round ->
                val everyWait = round < 6
                val said = t.wordsSaid.get()
                val go = CountDownLatch(1)
                t.beforeTheCall = {
                    t.beforeTheCall = null
                    go.await(20, TimeUnit.SECONDS)
                }
                var first: Planned? = null
                val a = thread { first = t.plan(q) }
                val held = came { t.beforeTheCall == null }
                if (everyWait) t.afterAWord = { Thread.currentThread().interrupt() }
                var kept = false
                val stopper = thread {
                    t.stop()
                    kept = Thread.interrupted()
                }
                val waits = came { t.wordsSaid.get() != said }
                val storm = AtomicBoolean(!everyWait)
                val struck = AtomicInteger()
                val interrupters = (0 until 2).map {
                    thread {
                        while (storm.get()) {
                            stopper.interrupt()
                            struck.incrementAndGet()
                        }
                    }
                }
                val stormed = everyWait || came { struck.get() > 1000 }
                val from = System.nanoTime()
                go.countDown()
                // the plan returns while the interrupts still come
                val returned = came(10) { !a.isAlive }
                slowest = maxOf(slowest, System.nanoTime() - from)
                val stopped = returned && came(10) { !stopper.isAlive }
                t.afterAWord = null
                storm.set(false)
                interrupters.forEach { it.join() }
                a.join()
                stopper.join()
                assertTrue(
                    "round $round: the plan was held ($held), a stop waited for it ($waits), the interrupts came ($stormed); " +
                        "the plan returned while they came ($returned), then the stop ($stopped), its thread interrupted still ($kept)",
                    held && waits && stormed && returned && stopped && kept,
                )
                val one = first!!.answered!!
                assertTrue("round $round", one.stopped || one.journeys == whole.journeys)
                assertEquals(whole.journeys, t.plan(q).answered!!.journeys)
            }
            println("12 stops interrupted all the while: the plan they waited for returned within ${slowest / 1_000_000} ms at the most")
        }
    }

    /**
     * No call meets a close, whatever the call: a number, a name, a line of the file's description, a word to
     * stop, a giving back of the working memory. Each is held where it has the timetable and is about to enter the
     * library; a close begun then waits for it (a quarter of a second later it has not returned); the call is let
     * go and gives what an open timetable gives; then the close returns, and the same call answers as for nothing.
     * (Only plans were held to this. A name read that met a close would read a file that is no longer mapped,
     * which ends the app; a giving back of the working memory would free what the close frees.)
     */
    @Test
    fun aCloseWaitsForEveryCallThatHasTheTimetable() {
        val calls = listOf<Pair<String, (Timetable) -> Any>>(
            "a number" to { it.number(Wire.N_STOPS) },
            "a name" to { it.text(Wire.T_STOP_NAME, 0) },
            "a line of the description" to { it.meta("timezone") },
            "a word to stop" to { it.stop(); "said" },
            "the working memory given back" to { it.trim() },
        )
        for ((name, call) in calls) {
            val t = Host.open(Host.data("edges"))
            val open = call(t)
            val (has, go) = CountDownLatch(1) to CountDownLatch(1)
            val closedUnderIt = AtomicBoolean(false)
            t.inACall = {
                t.inACall = null
                has.countDown()
                go.await(20, TimeUnit.SECONDS)
                // (a call that a close did not wait for is not let into a library that is gone)
                check(!closedUnderIt.get()) { "the timetable was closed under this call" }
            }
            var got: Any? = null
            val caller = thread { got = runCatching { call(t) }.getOrElse { it.toString() } }
            val held = has.await(10, TimeUnit.SECONDS)
            val closer = thread { t.close() }
            closer.join(250)
            val waited = closer.isAlive
            closedUnderIt.set(!waited)
            go.countDown()
            caller.join()
            closer.join()
            t.inACall = null
            assertTrue("$name: the call came to have the timetable ($held), and a close begun then waited for it ($waited)", held && waited)
            assertEquals(name, open, got)
            // closed: as for nothing
            val after = call(t)
            assertTrue("$name after the close: $after", after == Wire.NONE || after == "" || after == false || after == "said")
        }
    }

    /**
     * And at large: one thread reads a number, a name and a line of the description, says stop and asks the
     * working memory back, without a pause and on whichever timetable is the newest, while the file is opened and
     * closed 200 times. Each answer is an open timetable's or a closed one's, and nothing else. A call that met a
     * close would read memory that is gone: the JVM would end there (a run of the tests that ends without its
     * count of tests, and a file hs_err_pid beside it), or an answer would be neither.
     */
    @Test
    fun everyCallWhileTheFileIsOpenedAndClosed() {
        val file = Host.data("edges")
        val (stops, name, zone) = Host.open(file).use { Triple(it.number(Wire.N_STOPS), it.text(Wire.T_STOP_NAME, 0), it.meta("timezone")) }
        assertTrue("$stops stops, $name, $zone", stops > 0 && name.isNotEmpty() && zone.isNotEmpty())
        val newest = java.util.concurrent.atomic.AtomicReference(Host.open(file))
        val (calls, wrong) = AtomicInteger() to ConcurrentLinkedQueue<String>()
        val going = AtomicBoolean(true)
        val reader = thread {
            while (going.get()) {
                val t = newest.get()
                val n = t.number(Wire.N_STOPS)
                if (n != stops && n != Wire.NONE) wrong += "$n stops"
                val text = t.text(Wire.T_STOP_NAME, 0)
                if (text != name && text != "") wrong += "a stop named $text"
                val meta = t.meta("timezone")
                if (meta != zone && meta != "") wrong += "a timezone $meta"
                t.stop()
                t.trim()
                calls.incrementAndGet()
            }
        }
        var met = 0
        repeat(200) {
            val t = newest.get()
            val before = calls.get()
            val came = came { calls.get() >= before + 3 }
            t.close()
            if (came) met++
            newest.set(Host.open(file))
        }
        going.set(false)
        reader.join()
        newest.get().close()
        println("200 closes with every kind of call made all the while: ${calls.get()} rounds of the five calls, $met closes with calls on their timetable before them")
        assertTrue(wrong.take(5).toString(), wrong.isEmpty())
        assertEquals(200, met)
    }

    /**
     * `Native` and the glue name the same functions, both ways. A function the glue registers and `Native` lacks
     * fails the load, which every test here would show. The other way about nothing showed: a function of `Native`
     * that the glue does not register loads well and throws at its first call. So each of them is called once,
     * found by its mark and not by a list kept here: with handle 0, which is no timetable, and each answers as for
     * nothing.
     */
    @Test
    fun everyFunctionOfNativeIsOneTheGlueHas() {
        Host.library()
        val natives = Native::class.java.declaredMethods.filter { java.lang.reflect.Modifier.isNative(it.modifiers) }
        val said = natives.sortedBy { it.name }.map { function ->
            val arguments = function.parameterTypes.map<Class<*>, Any> {
                when (it) {
                    Long::class.javaPrimitiveType -> 0L
                    Int::class.javaPrimitiveType -> 0
                    IntArray::class.java -> IntArray(Wire.Q_LEN)
                    ByteArray::class.java -> ByteArray(0)
                    else -> error("${function.name} takes a ${it.name}: say here what it is called with")
                }
            }
            val got = try {
                function.invoke(null, *arguments.toTypedArray())
            } catch (e: java.lang.reflect.InvocationTargetException) {
                throw AssertionError("Native.${function.name} is not a function of the library's: ${e.cause}", e.cause)
            }
            "${function.name} ${if (got is IntArray || got is ByteArray) "an array" else got}"
        }
        assertEquals(
            listOf("abi ${Wire.ABI}", "close null", "meta null", "number ${Wire.NONE}", "open 0", "plan null", "stop null", "text null", "trim ${Wire.NO_TIMETABLE}"),
            said,
        )
    }

    /** After a close every function answers as for nothing, and none reaches the library. */
    @Test
    fun afterACloseEveryFunctionAnswersAsForNothing() {
        val t = Host.open(Host.data("edges"))
        val q = with(Host) { Query(Place.Stop(t.stopById("WA")), Place.Stop(t.stopById("WZ")), day = 0, time = hm(7, 55)) }
        assertTrue(t.trim())
        assertEquals(1, t.plan(q).answered!!.journeys.size)
        t.close()
        assertEquals(Wire.NONE, t.stops)
        assertEquals(Wire.NONE, t.trips)
        assertEquals(Wire.NONE, t.firstDay)
        assertEquals(Wire.NONE, t.number(Wire.N_STOP_LAT, 0))
        assertNull(t.dayOf(20270327))
        assertEquals("", t.text(Wire.T_STOP_NAME, 0))
        assertEquals("", t.meta("timezone"))
        assertFalse(t.trim())
        t.stop()
        val planned = t.plan(q)
        assertNull(planned.answered)
        assertEquals(NoAnswer.CLOSED, (planned as Planned.Refused).why)
        assertEquals("reason ${Wire.NO_TIMETABLE}", planned.said)
        val why = IntArray(1)
        assertNull(t.plan(q.numbers(t.bounds).query, null, null, null, why))
        assertEquals(Wire.NO_TIMETABLE, why[0])
        // the library itself, asked with no timetable, says the same (the glue's handle 0)
        assertNull(Native.plan(0, q.numbers(t.bounds).query, null, null, null, why.also { it[0] = 7 }))
        assertEquals(Wire.NO_TIMETABLE, why[0])
        assertEquals(Wire.NO_TIMETABLE, Native.trim(0))
        assertEquals(Wire.NONE, Native.number(0, Wire.N_STOPS, 0, 0))
        assertEquals(Wire.NO_DAY, Native.number(0, Wire.N_DAY_OF, 20270327, 0))
        assertNull(Native.text(0, Wire.T_STOP_NAME, 0, 0))
        Native.stop(0)
        Native.close(0)
        t.close()
    }
}
