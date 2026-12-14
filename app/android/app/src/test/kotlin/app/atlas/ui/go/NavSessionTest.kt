package app.atlas.ui.go

import app.atlas.geo.Geo
import app.atlas.guide.Cue
import app.atlas.guide.Detour
import app.atlas.guide.EarconKind
import app.atlas.guide.FeatureLookup
import app.atlas.guide.GuideSettings
import app.atlas.guide.HapticMeaning
import app.atlas.guide.Priority
import app.atlas.guide.Simulator
import app.atlas.model.Mode
import app.atlas.model.RouteRequest
import app.atlas.route.RouteResult
import app.atlas.route.Router
import app.atlas.services.Voice
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.flow.take
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.lang.management.ManagementFactory
import java.time.Instant
import java.time.ZoneId
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference
import kotlin.concurrent.thread

/**
 * A guided trip end to end on the real demo routes (BRouter's, from the Westerkerk): the `:guide` navigator's cues
 * reach the voice as speech, earcons and vibrations; leaving the route asks the router for a new one; the truck's hours
 * are counted.
 */
class NavSessionTest {
    /** A voice that keeps every cue, from whichever thread plays it. */
    class RecordingVoice : Voice {
        val cues: MutableList<Cue> = Collections.synchronizedList(ArrayList())
        private val said = MutableStateFlow<String?>(null)
        override val ready: StateFlow<Boolean> = MutableStateFlow(true)
        override val lastSaid: StateFlow<String?> = said
        override fun play(cue: Cue) {
            cues += cue
            if (cue is Cue.Speak) said.value = cue.text
        }

        override fun say(text: String, priority: Priority) = play(Cue.Speak(text, priority = priority))
        override fun repeat() = Unit
        override fun stop() = Unit
    }

    private val scope = CoroutineScope(Dispatchers.Unconfined)

    /** How many threads wait to enter [monitor]'s lock (BLOCKED on it). */
    private fun blockedOn(monitor: Any): Int {
        val id = System.identityHashCode(monitor)
        return ManagementFactory.getThreadMXBean().dumpAllThreads(false, false)
            .count { it.threadState == Thread.State.BLOCKED && it.lockInfo?.identityHashCode == id }
    }

    /** Whether [t] waits to enter [monitor]'s lock (BLOCKED on it). */
    private fun waitsFor(t: Thread, monitor: Any): Boolean {
        val info = ManagementFactory.getThreadMXBean().getThreadInfo(t.id) ?: return false
        return info.threadState == Thread.State.BLOCKED && info.lockInfo?.identityHashCode == System.identityHashCode(monitor)
    }

    /**
     * Whether a thread is blocked on the lock [holder] holds, in the coroutine of [NavSession]'s [what] (its frames are
     * `NavSession$<what>$1`'s: [NavSession.speak] is inline).
     */
    private fun waitsBehind(holder: Thread?, what: String): Boolean {
        holder ?: return false
        val inIt = "${NavSession::class.java.name}\$$what"
        return ManagementFactory.getThreadMXBean().dumpAllThreads(false, false).any { info ->
            info.threadState == Thread.State.BLOCKED && info.lockOwnerId == holder.id && info.stackTrace.any { it.className.startsWith(inIt) }
        }
    }

    /** Waits until [done], at most 10 s. */
    private fun until(what: String, done: () -> Boolean) {
        val end = System.currentTimeMillis() + 10_000
        while (!done() && System.currentTimeMillis() < end) Thread.sleep(5)
        assertTrue("timed out: $what", done())
    }
    private val start = Instant.parse("2026-10-14T08:00:00Z")

    private fun session(
        mode: Mode, voice: Voice = RecordingVoice(), router: Router = Router { RouteResult.NoRoute("none") }, tacho: TachoState? = null,
        features: FeatureLookup? = null, scope: CoroutineScope = this.scope,
    ): NavSession {
        val route = GoFixtures.fixture(mode)!!
        val req = RouteRequest(mode, listOf(route.points.first(), route.points.last()), vehicle = GoStore.defaultVehicle(mode))
        val settings = GuideSettings(mode = mode, vehicle = req.vehicle, zone = ZoneId.of("Europe/Amsterdam"))
        return NavSession(req, route, "Amsterdam Centraal", router, voice, settings, features, scope, demo = true, tachoStart = tacho)
    }

    @Test
    fun aRideIsSpokenPlayedAndFeltToTheEnd() {
        val voice = RecordingVoice()
        val s = session(Mode.BIKE, voice)
        val fixes = Simulator(s.view.value.route, start = start).fixes().toList()
        var lastAlong = -1.0
        for (f in fixes) {
            s.onFix(f)
            val v = s.view.value
            assertTrue("along goes forward", v.travelled >= lastAlong - 1.0)
            lastAlong = v.travelled
        }
        val v = s.view.value
        assertTrue(v.arrived)
        assertEquals(fixes.size, v.fixes)
        val spoken = voice.cues.filterIsInstance<Cue.Speak>().map { it.text }
        assertTrue("$spoken", spoken.any { "Singel" in it })
        // Each turn is heard before it is said, and felt: rising for right, two taps for left.
        val earcons = voice.cues.filterIsInstance<Cue.Earcon>().map { it.kind }
        assertTrue("$earcons", EarconKind.ARRIVE in earcons)
        assertTrue("$earcons", earcons.any { it == EarconKind.TURN_RIGHT || it == EarconKind.KEEP_RIGHT })
        val felt = voice.cues.filterIsInstance<Cue.Haptic>()
        assertTrue(felt.any { it.meaning == HapticMeaning.ARRIVE })
        felt.filter { it.meaning == HapticMeaning.RIGHT }.forEach { assertEquals(3, it.pulses) }
        felt.filter { it.meaning == HapticMeaning.LEFT }.forEach { assertEquals(2, it.pulses) }
        assertNotNull(v.instruction)
    }

    @Test
    fun theViewSaysTheNextTurnAndItsStreet() {
        val s = session(Mode.WALK)
        val fixes = Simulator(s.view.value.route, start = start).fixes().take(20).toList()
        fixes.forEach(s::onFix)
        val v = s.view.value
        val st = v.state!!
        assertNotNull(st.next)
        assertEquals(st.next!!.street ?: st.next!!.ref, v.street)
        assertTrue(v.instruction!!.isNotBlank())
        assertTrue(st.distanceToManeuver > 0)
        assertEquals(st.along, v.travelled, 1e-9)
    }

    @Test
    fun leavingTheRouteAsksForANewOneFromWhereYouAre() {
        val asked = ArrayList<RouteRequest>()
        val walk = GoFixtures.fixture(Mode.WALK)!!
        val router = Router { req ->
            asked += req
            RouteResult.Found(listOf(walk))
        }
        val s = session(Mode.WALK, router = router)
        // A wrong turn 300 m in, walking 250 m away without coming back.
        val fixes = Simulator(walk, start = start, detours = listOf(Detour(at = 300.0, turn = 90.0, length = 250.0))).fixes().toList()
        fixes.forEach(s::onFix)
        assertTrue("rerouted", asked.isNotEmpty())
        val req = asked.first()
        assertEquals(Mode.WALK, req.mode)
        assertTrue(Geo.distance(req.waypoints.last(), walk.points.last()) < 1.0)
        assertTrue("from off the route", Geo.distance(req.waypoints.first(), walk.points.first()) > 100)
        assertFalse(s.view.value.rerouting)
        assertNull(s.view.value.rerouteFailed)
    }

    @Test
    fun aFailedRerouteIsShown() {
        val walk = GoFixtures.fixture(Mode.WALK)!!
        val s = session(Mode.WALK, router = Router { RouteResult.NoData(listOf("E0_N50.rd5")) })
        Simulator(walk, start = start, detours = listOf(Detour(at = 300.0, turn = 90.0, length = 250.0))).fixes().forEach(s::onFix)
        assertNotNull(s.view.value.rerouteFailed)
    }

    @Test
    fun aTrucksHoursAreCounted() {
        val saved = ArrayList<TachoState>()
        val route = GoFixtures.fixture(Mode.TRUCK)!!
        val req = RouteRequest(Mode.TRUCK, listOf(route.points.first(), route.points.last()), vehicle = GoStore.defaultVehicle(Mode.TRUCK))
        val s = NavSession(
            req, route, "Haarlem", Router { RouteResult.NoRoute("") }, RecordingVoice(), GuideSettings(mode = Mode.TRUCK, vehicle = req.vehicle),
            null, scope, demo = true, tachoStart = TachoState(drivingSinceBreak = 3600), onTacho = { saved += it },
        )
        val fixes = Simulator(route, start = start).fixes().toList()
        fixes.forEach(s::onFix)
        val t = s.view.value.tacho!!
        val trip = (fixes.last().time.epochSecond - fixes.first().time.epochSecond)
        // Driven: the hour before, plus the trip less the stops at its end.
        assertTrue("block ${t.drivingSinceBreak} after a $trip s trip", t.drivingSinceBreak in 3600 + trip - 120..3600 + trip)
        assertTrue(saved.isNotEmpty())
    }

    @Test
    fun stopEndsTheSession() {
        val s = session(Mode.BIKE)
        s.stop()
        assertTrue(s.finished)
        val before = s.view.value
        Simulator(s.view.value.route, start = start).fixes().take(5).forEach(s::onFix)
        assertEquals(before, s.view.value)
    }

    @Test
    fun theDemoFeedIsTheSimulatorsFixes() = runBlocking {
        val route = GoFixtures.fixture(Mode.BIKE)!!
        val fixes = NavSession.demoFixes(route, start, interval = 1.0, speedup = 1000.0).take(5).toList()
        assertEquals(5, fixes.size)
        assertEquals(start, fixes.first().time)
        assertTrue(Geo.distance(fixes.first().location, route.points.first()) < 1.0)
    }

    /**
     * A repeat or a summary asked while a fix is being guided waits for no fix (the app maintainer, 19 November 2026,
     * batch 6 B10): the screen's button, the notification's and the headset's ask on the main thread, and a fix holds
     * the session while the next maneuver's landmark is looked up in the regions' stores, whose lock waits while a
     * store is filed anew. Here the first lookup holds until it is let go; the repeat and the summary are said after.
     */
    @Test
    fun aRepeatAndASummaryWaitForNoFix() {
        val asked = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val answered = AtomicBoolean(false)
        val held = FeatureLookup { _, _ ->
            if (asked.count > 0L) {
                asked.countDown()
                // held till the test lets go, which its finally does whatever happens (batch 8c, reader A's 8)
                letGo.await()
                answered.set(true)
            }
            emptyList()
        }
        val voice = RecordingVoice()
        val s = session(Mode.BIKE, voice, features = held, scope = CoroutineScope(Dispatchers.Default))
        val fixes = Simulator(s.view.value.route, start = start).fixes().toList()
        // the fixes as the session's scope feeds them, until one has looked for a landmark
        val feed = thread {
            for (f in fixes) {
                s.onFix(f)
                if (answered.get()) break
            }
        }
        val waited = try {
            assertTrue("a fix looked for a landmark", asked.await(10, TimeUnit.SECONDS))
            // asked from a thread of their own: a repeat or a summary that waited for the fix would wait there for the
            // test's let-go, and the test for it
            val asking = thread {
                s.repeat()
                s.summary()
            }
            until("the repeat and the summary are asked, or wait for the session") { !asking.isAlive || waitsFor(asking, s) }
            asking.isAlive
        } finally {
            letGo.countDown()
        }
        feed.join(10_000)
        assertFalse("the repeat and the summary waited for the fix's lookup", waited)
        val end = System.currentTimeMillis() + 10_000
        fun said() = synchronized(voice.cues) { voice.cues.filterIsInstance<Cue.Speak>().map { it.id } }
        while (System.currentTimeMillis() < end && !(said().any { it.startsWith("repeat") } && "summary" in said())) Thread.sleep(20)
        assertTrue("${said()}", said().any { it.startsWith("repeat") })
        assertTrue("${said()}", "summary" in said())
    }

    /**
     * A repeat or a summary that waited for a fix holding the session says nothing once the trip was stopped meanwhile
     * (the app maintainer, 23 November 2026, batch 7 point 5): neither asked whether it was, so the old instruction was
     * spoken after Stop, once the fix let go. On 9b2df0a3 Stop could not come between, the main thread waiting. Stop
     * comes once both wait to enter the session (30 November 2026, batch 8 point 2: it could come before either had
     * asked, so a question asked before the lock passed most runs). What holds here is that a question comes after the
     * cues are made: the repeat's and the summary's own in the session's lock while they are there, else [NavSession]'s
     * as each hands its cues on, asked before the speaking lock or in it; not that it is asked in the speaking lock (1
     * December 2026, batch 8 M6, reader Q's F2; 7 December 2026, batch 8c, reader A's 10).
     * [aSummaryWaitingToSpeakAsStopComesSaysNothing] holds the speaking lock's question where Stop comes while a
     * summary waits for that lock.
     */
    @Test
    fun aRepeatAndASummaryThatWaitedForAFixSayNothingAfterStop() {
        val asked = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val answered = AtomicBoolean(false)
        val held = FeatureLookup { _, _ ->
            if (asked.count > 0L) {
                asked.countDown()
                // held till the test lets go, which its finally does whatever happens (batch 8c, reader A's 8)
                letGo.await()
                answered.set(true)
            }
            emptyList()
        }
        val voice = RecordingVoice()
        val job = SupervisorJob()
        val s = session(Mode.BIKE, voice, features = held, scope = CoroutineScope(Dispatchers.Default + job))
        val fixes = Simulator(s.view.value.route, start = start).fixes().toList()
        val feed = thread {
            for (f in fixes) {
                s.onFix(f)
                if (answered.get()) break
            }
        }
        try {
            assertTrue("a fix looked for a landmark", asked.await(10, TimeUnit.SECONDS))
            // asked, and stopped, from threads of their own: what waited for the fix would wait there for the test's
            // let-go, and the test for it
            thread {
                s.repeat()
                s.summary()
            }
            until("the repeat and the summary wait to enter the session") { blockedOn(s) >= 2 }
            val stopping = thread { s.stop() }
            until("Stop returns, or waits for the session") { !stopping.isAlive || waitsFor(stopping, s) }
            assertFalse("Stop waited for the fix's lookup", stopping.isAlive)
        } finally {
            letGo.countDown()
        }
        feed.join(10_000)
        // the repeat and the summary have had their turn once the scope's children ended
        runBlocking { withTimeout(10_000) { job.children.forEach { it.join() } } }
        val said = synchronized(voice.cues) { voice.cues.filterIsInstance<Cue.Speak>().map { it.id } }
        assertFalse("$said", said.any { it.startsWith("repeat") || it == "summary" })
    }

    /**
     * The cue a fix made as Stop came is not played (the app maintainer, 30 November 2026, batch 8 point 2): the fix
     * that held the session, looking its next step's landmark up for the cue's words, played the cue once it had it,
     * after Stop had returned, asking nothing. The fix's lookup is held till Stop has returned, and Stop returns before
     * the lookup is let go (1 December 2026, batch 8 M7, reader Q's F4: speaking on the session's own lock, Stop waited
     * for the lookup, the stall of batch 6 B10, and this passed 5 s later). The lookup waits for the test, not for a
     * time, and Stop comes from a thread of its own: a Stop that waits for the lookup fails at once, and a slow one is
     * not read as one that waited (7 December 2026, batch 8c, reader A's 8: let go after 5 s, a Stop slowed that long
     * by a loaded runner failed a right tree).
     */
    @Test
    fun aCueTheFixMadeAsStopCameIsNotPlayed() {
        val asked = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val answered = AtomicBoolean(false)
        val held = FeatureLookup { _, _ ->
            if (asked.count > 0L) {
                asked.countDown()
                // held till the test lets go, which its finally does whatever happens (batch 8c, reader A's 8)
                letGo.await()
                answered.set(true)
            }
            emptyList()
        }
        val voice = RecordingVoice()
        val s = session(Mode.BIKE, voice, features = held)
        val fixes = Simulator(s.view.value.route, start = start).fixes().toList()
        val feed = thread {
            for (f in fixes) {
                s.onFix(f)
                if (answered.get()) break
            }
        }
        val atStop = try {
            assertTrue("a fix looked for a landmark", asked.await(10, TimeUnit.SECONDS))
            val stopping = thread { s.stop() }
            until("Stop returns, or waits for the session") { !stopping.isAlive || waitsFor(stopping, s) }
            assertFalse("Stop waited for the lookup", stopping.isAlive)
            synchronized(voice.cues) { voice.cues.size }
        } finally {
            letGo.countDown()
        }
        feed.join(10_000)
        assertFalse("the feed ended", feed.isAlive)
        assertEquals("nothing played after Stop: ${synchronized(voice.cues) { voice.cues.drop(atStop) }}", atStop, voice.cues.size)
    }

    /**
     * A repeat that looks the next maneuver's landmark up itself says nothing where Stop came while it looked (the app
     * maintainer, 30 November 2026, batch 8 point 2): it asked before the lookup, which waits on a store's lock while
     * the store is filed anew, so Stop pressed meanwhile still heard the old instruction. The repeat's lookup is held
     * till the test lets it go, the fixes before it taken up to the first that looks a landmark up itself.
     */
    @Test
    fun aRepeatThatLookedItsLandmarkUpAsStopCameSaysNothing() {
        val route = session(Mode.BIKE).view.value.route
        val fixes = Simulator(route, start = start).fixes().toList()
        // how many fixes come before the first that looks a landmark up: the repeat after them looks the next one up
        val looked = AtomicBoolean(false)
        val probe = session(Mode.BIKE, features = FeatureLookup { _, _ -> looked.set(true); emptyList() })
        val before = fixes.indexOfFirst { probe.onFix(it); looked.get() }
        assertTrue("a fix looks a landmark up, after another: $before", before > 0)
        val feed = Thread.currentThread()
        val asked = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        // the repeat's own lookup, off the feed's thread, held till the test lets it go
        val held = FeatureLookup { _, _ ->
            if (Thread.currentThread() != feed && asked.count > 0L) {
                asked.countDown()
                // held till the test lets go, which its finally does whatever happens (batch 8c, reader A's 8)
                letGo.await()
            }
            emptyList()
        }
        val voice = RecordingVoice()
        val job = SupervisorJob()
        val s = session(Mode.BIKE, voice, features = held, scope = CoroutineScope(Dispatchers.Default + job))
        fixes.take(before).forEach(s::onFix)
        s.repeat()
        try {
            assertTrue("the repeat looked its landmark up", asked.await(10, TimeUnit.SECONDS))
            // Stop from a thread of its own: one that waited for the repeat's lookup would wait there for the test's
            // let-go, and the test for it
            val stopping = thread { s.stop() }
            until("Stop returns, or waits for the session") { !stopping.isAlive || waitsFor(stopping, s) }
            assertFalse("Stop waited for the repeat's lookup", stopping.isAlive)
        } finally {
            letGo.countDown()
        }
        runBlocking { withTimeout(10_000) { job.children.forEach { it.join() } } }
        val said = synchronized(voice.cues) { voice.cues.filterIsInstance<Cue.Speak>().map { it.id } }
        assertFalse("$said", said.any { it.startsWith("repeat") })
    }

    /**
     * Stop returns once a cue being handed to the voice is handed on, never while it is (the app maintainer,
     * 30 November 2026, batch 8 point 2): a repeat that asked before Stop and handed its cue on after it returned spoke
     * after Stop. The voice here holds the repeat's cue as it is handed on; Stop waits for it, and nothing comes after.
     */
    @Test
    fun stopReturnsOnceTheCueBeingHandedOnIs() {
        val handing = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val inner = RecordingVoice()
        // held only off the test's own thread: a repeat played on the caller's (batch 6 B10's wrong version) would hold
        // the test itself
        val caller = Thread.currentThread()
        val voice = object : Voice by inner {
            override fun play(cue: Cue) {
                if (cue is Cue.Speak && cue.id.startsWith("repeat") && handing.count > 0L && Thread.currentThread() != caller) {
                    handing.countDown()
                    // held till the test lets go, which its finally does whatever happens (batch 8c, reader A's 8)
                    letGo.await()
                }
                inner.play(cue)
            }
        }
        val job = SupervisorJob()
        val s = session(Mode.BIKE, voice, scope = CoroutineScope(Dispatchers.Default + job))
        Simulator(s.view.value.route, start = start).fixes().take(3).forEach(s::onFix)
        s.repeat()
        var stopping: Thread? = null
        try {
            assertTrue("the repeat hands its cue on", handing.await(10, TimeUnit.SECONDS))
            val t = thread { s.stop() }
            stopping = t
            until("Stop waits or returns") { t.state == Thread.State.BLOCKED || !t.isAlive }
            assertEquals("Stop waits while a cue is handed on", Thread.State.BLOCKED, t.state)
        } finally {
            letGo.countDown()
        }
        stopping!!.join(10_000)
        val atStop = synchronized(inner.cues) { inner.cues.size }
        runBlocking { withTimeout(10_000) { job.children.forEach { it.join() } } }
        assertTrue("the repeat spoke before Stop returned", synchronized(inner.cues) { inner.cues.any { it is Cue.Speak && it.id.startsWith("repeat") } })
        assertEquals("nothing played after Stop", atStop, inner.cues.size)
    }

    /**
     * A summary waiting to hand its cues on as Stop comes says nothing (the app maintainer, 1 December 2026, batch 8
     * M6, reader Q's F3 and F5): the summary asks whether the trip was stopped, and asks it in the speaking lock once
     * it has the lock, not before it waits for it. The voice holds the repeat's cue in play, so the repeat holds the
     * lock; the summary waits for it; Stop comes from inside the held play, on the repeat's thread; then the play goes
     * on. No seam: the threads' states say who waits behind whom.
     */
    @Test
    fun aSummaryWaitingToSpeakAsStopComesSaysNothing() {
        val handing = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val repeating = AtomicReference<Thread>()
        val inside = AtomicReference<() -> Unit>()
        val inner = RecordingVoice()
        // held only off the test's own thread: a repeat played on the caller's (batch 6 B10's wrong version) would hold
        // the test itself
        val caller = Thread.currentThread()
        val voice = object : Voice by inner {
            override fun play(cue: Cue) {
                if (cue is Cue.Speak && cue.id.startsWith("repeat") && handing.count > 0L && Thread.currentThread() != caller) {
                    repeating.set(Thread.currentThread())
                    handing.countDown()
                    // held till the test lets go, after it said what Stop does inside; its finally lets go whatever
                    // happens (batch 8c, reader A's 8: let go by itself after 10 s, the play went on without Stop)
                    letGo.await()
                    inside.get()?.invoke()
                }
                inner.play(cue)
            }
        }
        fun said() = synchronized(inner.cues) { inner.cues.filterIsInstance<Cue.Speak>().map { it.id } }
        val job = SupervisorJob()
        val s = session(Mode.BIKE, voice, scope = CoroutineScope(Dispatchers.Default + job))
        Simulator(s.view.value.route, start = start).fixes().take(3).forEach(s::onFix)
        s.repeat()
        try {
            assertTrue("the repeat hands its cue on", handing.await(10, TimeUnit.SECONDS))
            s.summary()
            until("the summary waits for the lock the repeat holds, or was said") { waitsBehind(repeating.get(), "summary") || "summary" in said() }
            inside.set { s.stop() }
        } finally {
            letGo.countDown()
        }
        runBlocking { withTimeout(10_000) { job.children.forEach { it.join() } } }
        assertTrue("stopped", s.finished)
        assertFalse("${said()}", "summary" in said())
    }

    /**
     * The trip is finished when the voice is stopped (the app maintainer, 7 December 2026, batch 8c, reader A's 9):
     * Stop says so in the speaking lock before it stops the voice, so a cue waiting for the lock finds the trip
     * finished. Said after the lock was let go, a cue could take the lock between and be handed on after the voice was
     * stopped, and no test saw it. The voice's own stop reads the session's word. This holds a little more than the
     * need: said after the voice is stopped, still in the lock, would be as safe, and fail here.
     */
    @Test
    fun theTripIsFinishedWhenTheVoiceIsStopped() {
        val atStop = AtomicReference<Boolean>()
        lateinit var s: NavSession
        val voice = object : Voice by RecordingVoice() {
            override fun stop() = atStop.set(s.finished)
        }
        s = session(Mode.BIKE, voice)
        s.stop()
        assertEquals("finished when the voice was stopped", true, atStop.get())
    }

    /**
     * A repeat and a summary wait on one of IO's threads, not Default's (the app maintainer, 23 November 2026, batch 7
     * point 5): Default has as many threads as cores, so a few presses while a fix held the session stalled the
     * windows, the search and all else there. Here every one of Default's threads is held, and both are said all the
     * same. A thread's name cannot tell the two: IO's threads are Default's pool's, each a `DefaultDispatcher-worker`.
     * Default is full however many of its threads the test itself held: on a runner of two cores where another
     * coroutine holds one, the test holds the other (30 November 2026, batch 8 point 2: it asserted it held two at
     * least, and failed there), and where others hold them all, none.
     */
    @Test
    fun aRepeatAndASummaryAreSaidThoughEveryOneOfDefaultsThreadsIsHeld() {
        val voice = RecordingVoice()
        val s = session(Mode.BIKE, voice, scope = CoroutineScope(Dispatchers.Default))
        // a few fixes, so that there is an instruction to repeat
        Simulator(s.view.value.route, start = start).fixes().take(3).forEach(s::onFix)
        val hold = CountDownLatch(1)
        try {
            // Default is full where one more task on it does not start within half a second
            var held = 0
            while (held < 512) {
                val started = CountDownLatch(1)
                CoroutineScope(Dispatchers.Default).launch {
                    started.countDown()
                    hold.await(60, TimeUnit.SECONDS)
                }
                if (!started.await(500, TimeUnit.MILLISECONDS)) break
                held++
            }
            assertTrue("Default full, $held of its threads held by the test", held < 512)
            s.repeat()
            s.summary()
            val end = System.currentTimeMillis() + 5_000
            fun said() = synchronized(voice.cues) { voice.cues.filterIsInstance<Cue.Speak>().map { it.id } }
            while (System.currentTimeMillis() < end && !(said().any { it.startsWith("repeat") } && "summary" in said())) Thread.sleep(20)
            assertTrue("$held of Default's threads held: ${said()}", said().any { it.startsWith("repeat") } && "summary" in said())
        } finally {
            hold.countDown()
        }
    }
}
