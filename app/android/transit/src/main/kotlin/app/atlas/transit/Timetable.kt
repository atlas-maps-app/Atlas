package app.atlas.transit

import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.locks.LockSupport
import java.util.concurrent.locks.ReentrantLock
import java.util.concurrent.locks.ReentrantReadWriteLock
import kotlin.concurrent.read
import kotlin.concurrent.withLock

/** Why a file gave no timetable. */
enum class Why {
    /** The planner's library did not load: the app goes on without public transport. */
    NO_LIBRARY,

    /** The path is empty, too long, or no file is there that may be read. */
    NO_FILE,

    /** Not a regular file (a folder, a pipe: said without a wait), an empty one, or the system would not map it. */
    NOT_MAPPED,
    NO_MEMORY,

    /** Not a timetable file, or cut short before its table. */
    NOT_A_TIMETABLE,

    /** A version this library does not read. */
    BAD_VERSION,

    /** A section missing, there twice, outside the file, or of the wrong length. */
    BAD_SECTION,

    /** A number that points outside what it names, or passes a bound. */
    BAD_RECORD,

    /** The file does not say which days it covers. */
    BAD_DAYS,

    /** A timetable, but what a plan on it needs at the least would pass [Bounds.memoryMost]. */
    TOO_LARGE,

    /** A reason this side has no name for. */
    UNKNOWN;

    internal companion object {
        fun of(code: Int): Why = when (code) {
            Native.NO_PATH, Native.NO_FILE -> NO_FILE
            Native.NOT_MAPPED -> NOT_MAPPED
            Native.NO_MEMORY -> NO_MEMORY
            Wire.NOT_A_TIMETABLE -> NOT_A_TIMETABLE
            Wire.BAD_VERSION -> BAD_VERSION
            Wire.BAD_SECTION -> BAD_SECTION
            Wire.BAD_RECORD -> BAD_RECORD
            Wire.BAD_DAYS -> BAD_DAYS
            Wire.TOO_LARGE -> TOO_LARGE
            else -> UNKNOWN
        }
    }
}

/** What opening a file gave: the timetable, or why there is none. Nothing is thrown either way. */
sealed interface Opened {
    class Open(val timetable: Timetable) : Opened

    /** [said] is a line for a log: the reason's number, or why the library did not load. */
    class Refused(val why: Why, val said: String) : Opened

    /** The timetable, or null where there is none. */
    val opened: Timetable? get() = (this as? Open)?.timetable
}

/** Why a plan gave no answer. A plan that finds no journey gives an answer, with none: it is not among these. */
enum class NoAnswer {
    /** The timetable is closed or closing. */
    CLOSED,

    /**
     * The query could not be read. Of what a [Query] can say that is: a time below 0, a moment or a window past
     * its most ([Wire.MAX_QUERY_TIME], [Wire.MAX_WINDOW]), a kind's name that is no text, and two things this side
     * refuses itself, with the count in [Planned.Refused.said]: more than [Wire.MAX_WISHES] wishes, and an outline
     * of more than [What.Outline.MOST_CORNERS] corners. Every other number outside its bounds is taken as the
     * nearest inside: by the library, and by this side where the library would refuse the query (a wish's or a
     * walk's seconds below 0, a circle's radius below 0: 0). But for two. A [Walk] of [Wire.MAX_WALK_S] seconds
     * or more, or to no stop of the timetable, is left out, not taken as the longest walk or as another stop. And
     * one of a [Query]'s numbers that may be left as it is ([Query.window] to [Query.stepsK]): below 0 it is the
     * planner's own and not its least (`horizon = -1` asks for a day; [Query.labels] and [Query.stepsK] below 0
     * are the planner's own too, not the timetable's [Bounds.labels] and [Bounds.stepsK], and the labels are held
     * all the same to what [Bounds.memoryMost] leaves, as every plan's are). `abi/include/atlas_transit.h` lists
     * all the library refuses under "What is refused"; the rest of it no [Query] can say.
     */
    UNREADABLE,

    /** Another plan on the timetable was under way. [Timetable] lets no plan meet another, so this is a fault to write down. */
    BUSY,

    /**
     * No memory for the query's numbers or the answer's: the library's, this side's, or the JVM's own (its
     * OutOfMemoryError is not thrown on: it is this).
     */
    NO_MEMORY,

    /** A reason this side has no name for, or an answer whose numbers do not read: the two sides are not of one build. */
    UNKNOWN;

    internal companion object {
        fun of(code: Int): NoAnswer = when (code) {
            Wire.NO_TIMETABLE -> CLOSED
            Wire.UNREADABLE -> UNREADABLE
            Wire.BUSY -> BUSY
            Native.NO_MEMORY_TO_PLAN -> NO_MEMORY
            else -> UNKNOWN
        }
    }
}

/** What a plan gave: the answer, or why there is none (and then nothing was planned). Nothing is thrown either way. */
sealed interface Planned {
    class Answered(val answer: Answer) : Planned

    /** [said] is a line for a log. */
    class Refused(val why: NoAnswer, val said: String) : Planned

    /** The answer, or null where there is none. */
    val answered: Answer? get() = (this as? Answered)?.answer
}

/**
 * An open timetable: a country's public transport, planned on the phone.
 *
 * **Its file.** [open] maps the file into native memory, where it stays until [close]; the bytes must not change
 * meanwhile. So a timetable is never rewritten where it lies: a new one is written beside the old, under another
 * name, held to its size and hash, and renamed over it; and the old timetable is closed before that rename, the new
 * one opened after it. (A mapped file rewritten in place changes under the planner; cut short, reading it is a
 * fault that ends the app.) The same fault ends the app where the storage the file lies on goes away while the
 * timetable is open, a card taken out: a timetable is kept on storage that stays, or closed before it goes.
 * [open] checks the file's form, not who made it.
 *
 * **Threads.** Every function may be called from any thread. Numbers and names are read at any time, during a plan
 * too. One plan runs at a time on a timetable: a second waits until none runs, and of several that wait any may be
 * the next (no order is promised, the order of their calls neither). [stop] ends the plan under way from another
 * thread and keeps those that wait from beginning, and [close] does so by itself and waits until no call is in
 * the library; after [close] every function answers as for nothing: no answer, no names, [Wire.NONE].
 *
 * **What waits, and what ends a wait.** [plan] keeps its thread until it returns: while it waits its turn, and
 * while it plans. [stop] and [close] end both, and nothing else does: interrupting the thread does not, and
 * cancelling a coroutine that called [plan] does not. A cancelled coroutine's plan waits its turn, runs whole and
 * gives its answer to nobody, with its thread and the timetable's turn kept all the while: whoever cancels says
 * [stop]. And [stop] is the timetable's, not a caller's: it is for every plan whose call was made before it,
 * whoever asked for that plan, so a plan another screen asked of the same timetable ends with it. [stop] and
 * [close] wait until the plan under way has returned, and [open] and the first plans on a day take a moment and
 * memory for a country's file: none of them on the thread that draws.
 *
 * **Memory.** A timetable keeps its working memory from one plan to the next, as large as the largest plan so far
 * made it and no larger than its [bounds] allow: [trim] gives it back when the screen is left or the system asks
 * for memory, and the next plan makes it again. An answer's numbers are the call's own: nothing of an answer stays
 * with the timetable. All of it is native memory, which the collector neither counts nor frees: a timetable let go
 * without [close] keeps its file mapped and its index and working memory for as long as the process lives.
 * Whoever opens one closes it.
 */
class Timetable private constructor(private var handle: Long, val bounds: Bounds) : AutoCloseable {
    /**
     * Held shared by every call into the library, and alone by the close: no call meets it.
     *
     * It is the JDK's, as the gate and its condition are, and an OutOfMemoryError inside the JDK's own locks is
     * beyond what this class holds: [plan], [stop] and [close] say what follows from one. That is read off the
     * JDK's code (17's, and the copy Android carries) and not traced, and nothing here can make the JDK fail
     * there, so no test holds it either way.
     */
    private val life = ReentrantReadWriteLock()

    /**
     * One plan at a time: the library refuses a second as busy, and here it waits. A giving back of the working
     * memory holds it too, for its moment: the library refuses a plan that meets one.
     */
    private val planning = ReentrantLock()

    /**
     * The words to stop, counted, and the plan whose call is in the library: the count that plan read as its
     * call was made, or [NO_PLAN]. The count is read and written under [gate], and so is the plan as it enters;
     * a plan that comes back says so without the gate (below), and [returned] is told when it has.
     *
     * The library hears a word to stop only from its call's first line on, and no thread can see another's call
     * reach that line. So [stop] does not rely on one word. A plan reads the count as its call is made; a word
     * said since is for it. Before it enters the library it looks again, under the gate, and either finds a word
     * and does not begin, or says that it is in the library from here on: and to a plan that has said so, [stop]
     * says its word until the call has returned.
     *
     * A plan that comes back writes [NO_PLAN] without the gate, and only then takes it to tell whoever waits:
     * taking the gate can need memory (a lock that must queue makes a place for its thread), and the way out of
     * a plan that had none is the one that may find none again. Had it to take the gate first, a plan that could
     * not was in the library for good by these books, with every later [stop] saying its word to it for ever and
     * a [close] waiting behind that stop. A stop that is not told looks again a millisecond after its word.
     * (A stop half told is another matter, and the JDK's: [stop] says it.)
     *
     * So a stop ends by its own look, whoever holds the gate, and nothing more is done for a stop that is
     * interrupted all the while. A wait that finds its thread interrupted throws before it lets the gate go: such
     * a stop says its word without a pause and keeps the gate until the plan is back. Whoever stands before the
     * gate meanwhile waits for that long, the plan's last milliseconds, and nobody for good: the plan that is
     * back and would tell the stop so (its call returns that much later), a plan whose call is being made,
     * another stop. (The gate was fair, and such a stop gave it up between two words, from when a plan said that
     * it was back under the gate. Since it does not, the two only let those others in a little sooner, a fair
     * gate queues, and so asks for memory, where a free one is simply taken, and no test failed without them.)
     *
     * That a word reaches no plan whose call was made after it (the header asks it of whoever says a word again:
     * `abi/include/atlas_transit.h`, at `atlas_transit_stop`) is held by no test: only a race could show it. It
     * rests on three things. The stop's look passes over a plan that read the count with this word in it. The
     * word is said with the gate held: the look can be out of date, since a plan says that it is back without the
     * gate, and the word then goes to a library with no call, which hears nothing; but every plan enters the
     * library through the gate, so none whose call came after the word begins between the look and the word.
     * Said with the gate let go, the word could end such a plan. And [under] is volatile: by that alone the look
     * is right where the stop was not told that the plan is back (no memory for the telling).
     */
    private val gate = ReentrantLock()
    private val returned = gate.newCondition()
    private var words = 0L

    @Volatile
    private var under = NO_PLAN

    /** One close at a time. */
    private val closing = Any()

    /** Set as a close begins: a plan that has not begun by then begins no more. */
    @Volatile
    private var closed = false

    /**
     * For this module's tests, which hold what [stop] promises where a word would be lost: run on the planning
     * thread once its call counts as in the library and before it is there; how many times [stop] has said its
     * word to the library, and what is run on the stopping thread after each word, before it waits; and whether a
     * plan waits its turn.
     */
    @Volatile
    internal var beforeTheCall: (() -> Unit)? = null
    internal val wordsSaid = AtomicInteger()

    @Volatile
    internal var afterAWord: (() -> Unit)? = null
    internal val waiting: Boolean get() = planning.hasQueuedThreads()

    /** For this module's tests: run before a name or a line of the file's description is read. */
    @Volatile
    internal var beforeAName: (() -> Unit)? = null

    /**
     * For this module's tests, which hold that a plan throws nothing and is back where the gate has no memory
     * for it: run where a plan takes the gate on its way in (the count of words, read as its call is made) and on
     * its way out (to tell a stop that waits), before it is taken.
     */
    @Volatile
    internal var atTheGate: (() -> Unit)? = null

    /**
     * For this module's tests, which hold that a stop and a close go on where there is no memory for a wait: run
     * before each of their waits (a stop's between two words, a close's for the timetable).
     */
    @Volatile
    internal var atAWait: (() -> Unit)? = null

    /**
     * For this module's tests, which hold that no call meets a close: run by every call that reads the timetable
     * once it has it (open, and kept from closing), before it enters the library.
     */
    @Volatile
    internal var inACall: (() -> Unit)? = null

    /** A call into the library: with the timetable open and kept so until it returns, or [nothing]. */
    private inline fun <T> read(nothing: T, call: (Long) -> T): T = life.read {
        if (handle == 0L) {
            nothing
        } else {
            inACall?.invoke()
            call(handle)
        }
    }

    /**
     * A name's bytes as text. Where the JVM has no memory for them it throws an OutOfMemoryError, in the library's
     * call or here: nothing is thrown on, and the name is empty.
     */
    private inline fun named(bytes: (Long) -> ByteArray?): String = try {
        beforeAName?.invoke()
        read(null, bytes).decoded()
    } catch (e: OutOfMemoryError) {
        ""
    }

    /** A plan's answer or why there is none; where memory ran out on the way (an OutOfMemoryError), that. */
    private inline fun orNoMemory(plan: () -> Planned): Planned = try {
        plan()
    } catch (e: OutOfMemoryError) {
        Planned.Refused(NoAnswer.NO_MEMORY, "no memory: ${e.message}")
    }

    /**
     * A number of the timetable: [what] says which ([Wire.N_STOPS] and its neighbours), [id] is the stop, line,
     * route or trip, [at] the place along a route where one is asked for. [Wire.NONE] where there is none (the
     * header says which three numbers have -1 as a value of their own).
     */
    fun number(what: Int, id: Int = 0, at: Int = 0): Int =
        read(if (what == Wire.N_DAY_OF) Wire.NO_DAY else Wire.NONE) { Native.number(it, what, id, at) }

    /**
     * A name of the timetable ([Wire.T_STOP_NAME] and its neighbours); empty where there is none, and where there
     * was no memory to read it (nothing is thrown).
     */
    fun text(what: Int, id: Int = 0, at: Int = 0): String = named { Native.text(it, what, id, at) }

    /**
     * A line of the file's description of itself, by its key ("feed_version", "timezone"); empty where it has none,
     * and where there was no memory to read it.
     */
    fun meta(key: String): String = named { Native.meta(it, key.toByteArray(Charsets.UTF_8)) }

    /** How many stops, lines, routes and trips: each is named by a number below its count. */
    val stops: Int get() = number(Wire.N_STOPS)
    val lines: Int get() = number(Wire.N_LINES)
    val routes: Int get() = number(Wire.N_ROUTES)
    val trips: Int get() = number(Wire.N_TRIPS)

    /** The file's first day as YYYYMMDD (day 0), and how many days it covers. */
    val firstDay: Int get() = number(Wire.N_FIRST_DAY)
    val days: Int get() = number(Wire.N_DAYS)

    /** The day a date (YYYYMMDD) is, which may lie outside the file's days; null for a number that is no date. */
    fun dayOf(date: Int): Int? = number(Wire.N_DAY_OF, date).takeIf { it != Wire.NO_DAY }

    /**
     * Plans. An answer, which may have no journey; or why there is none ([NoAnswer]: the timetable is closed or
     * closing, the query could not be read), and then nothing was planned: never an answer to part of the
     * question. An answer that a cap cut short, that [stop] ended, or that asks past the file's days says so
     * ([Answer.cutBy], [Answer.stopped], [Answer.outside]). A query with an outline of more corners than
     * [What.Outline.MOST_CORNERS], or with more than [Wire.MAX_WISHES] wishes, is not handed to the planner: it
     * could not be read. Nothing is thrown, where
     * memory is short neither: [NoAnswer.NO_MEMORY] then, and the timetable goes on. An OutOfMemoryError inside the
     * JDK's own locks is beyond what this class holds: a read hold that the lock counted and had no memory to record
     * is never given back, and no [close] ends after it; and a waiting [stop] that the condition took off its list
     * and had no memory to queue for the gate, as this plan told it that it is back, never returns: it waits out
     * its millisecond and then goes round without sleeping, a core held with its thread, for good.
     *
     * It keeps its thread until it returns, while it waits its turn (in no promised order) and while it plans.
     * [stop] and [close] end both; an interrupt of the thread ends neither and is kept for the caller, and a
     * coroutine's cancel ends neither.
     */
    fun plan(query: Query): Planned {
        return orNoMemory {
            // the call is made: a word to stop said from here on is for this plan, while its numbers are made too
            val made = said()
            if (query.wishes.size > Wire.MAX_WISHES) {
                return Planned.Refused(NoAnswer.UNREADABLE, "${query.wishes.size} wishes: ${Wire.MAX_WISHES} at the most")
            }
            for (wish in query.wishes) {
                val corners = (wish.what as? What.Outline)?.corners?.size ?: continue
                if (corners > What.Outline.MOST_CORNERS) {
                    return Planned.Refused(NoAnswer.UNREADABLE, "an outline of $corners corners: ${What.Outline.MOST_CORNERS} at the most")
                }
            }
            val numbers = query.numbers(bounds)
            planned(numbers.query, numbers.fromWalks, numbers.toWalks, numbers.wishes, made)
        }
    }

    /**
     * The words to stop said so far: what a plan reads as its call is made. (Under the gate, which may have no
     * memory for whoever must wait before it: an OutOfMemoryError then, which every caller ends.)
     */
    private fun said(): Long {
        atTheGate?.invoke()
        return gate.withLock { words }
    }

    /**
     * The same by the numbers that cross (the header's arrays), for whoever holds this side to the library's.
     * [made] is the count of words as the call was made, where that was before the numbers were.
     */
    internal fun planned(query: IntArray, fromWalks: IntArray?, toWalks: IntArray?, wishes: IntArray?, made: Long? = null): Planned = orNoMemory {
        val why = IntArray(1)
        val answer = plan(query, fromWalks, toWalks, wishes, why, made) ?: return Planned.Refused(NoAnswer.of(why[0]), "reason ${why[0]}")
        val read = Answer.of(answer) ?: return Planned.Refused(NoAnswer.UNKNOWN, "an answer of ${answer.size} numbers that does not read")
        Planned.Answered(read)
    }

    /**
     * The answer's numbers as they cross, or null with the reason in `why[0]`: the library's, [Wire.NO_TIMETABLE]
     * for a timetable that is closed or closing, or [Native.NO_MEMORY_TO_PLAN], which is also said where the JVM had
     * no memory for the answer's array, or for a place before the gate as the call is made (its OutOfMemoryError
     * ends here).
     */
    internal fun plan(
        query: IntArray, fromWalks: IntArray?, toWalks: IntArray?, wishes: IntArray?, why: IntArray = IntArray(1), called: Long? = null,
    ): IntArray? {
        // (the call was made when the count was read: a word to stop said since is for this plan)
        val made = try {
            called ?: said()
        } catch (e: OutOfMemoryError) {
            why[0] = Native.NO_MEMORY_TO_PLAN
            return null
        }
        why[0] = Wire.NO_TIMETABLE
        return planning.withLock {
            read(null) {
                if (closed) return@read null
                // in the library from here on, or not at all
                val begins = gate.withLock { (words == made).also { none -> if (none) under = made } }
                if (!begins) return@read Answer.stoppedUnbegun()
                try {
                    beforeTheCall?.invoke()
                    Native.plan(it, query, fromWalks, toWalks, wishes, why)
                } catch (e: OutOfMemoryError) {
                    why[0] = Native.NO_MEMORY_TO_PLAN
                    null
                } finally {
                    // back, and said so before the gate is asked for anything (see `gate`)
                    under = NO_PLAN
                    try {
                        atTheGate?.invoke()
                        gate.withLock { returned.signalAll() }
                    } catch (e: OutOfMemoryError) {
                        // (nobody is told: the stop that waits looks again a millisecond after its word. Unless
                        // the error came from inside the telling, with that stop off the condition and not yet
                        // queued for the gate: the JDK's own, and beyond what this class holds. See `stop`.)
                    }
                }
            }
        }
    }

    /**
     * Stops every plan whose call to [plan] was made before this one to [stop], from any thread and whoever made
     * that call: the word is the timetable's, and a plan another screen asked of the same timetable ends with it.
     * It is for whoever no longer waits (a new destination was typed, the screen was left, the coroutine that
     * called [plan] was cancelled, which by itself ends nothing). The word is never lost. A plan that waits its
     * turn does not begin; the plan under way ends within milliseconds; each gives an answer that says
     * [Answer.stopped] (unless it had ended already), and nobody is shown it. This waits: it returns once the plan
     * that was under way has returned, those milliseconds, and so it is not for the thread that draws. A plan
     * whose call is made afterwards runs whole, and with no plan's call made this does nothing.
     *
     * Where memory is short: a word that is counted is said to its end. The wait between two words makes a place
     * for its thread, and where there is no memory for one the pause is kept without it. Before the word is
     * counted there are two places that can need memory, taking the timetable for the call and taking the gate
     * (each can make a place for its thread too): an OutOfMemoryError from there reaches the caller, and then
     * nothing was said and no plan was stopped. "Never lost" is of a stop that returns. An OutOfMemoryError inside
     * the JDK's own locks is beyond what this class holds: where taking the timetable failed after the lock had
     * counted the hold and before it recorded whose it is, the hold is never given back and no [close] ends after
     * it; and where the plan that is back found no memory inside its telling, with this stop taken off the
     * condition and not yet queued for the gate, the stop neither wakes nor times out: once its millisecond is
     * over it goes round `awaitNanos`'s loop without sleeping, and holds a core as well as its thread, for good
     * (JDK 17.0.21's code, read; Android's copy was not read for this).
     */
    fun stop() {
        read(Unit) { open ->
            var interrupted = false
            gate.withLock {
                val word = ++words
                // The plan in the library whose call was made before this word is told, and told again until its
                // call has returned: a word said before the library took the call is lost there, and nothing
                // shows from here whether it was. (A plan that entered after this word is none of this word's.)
                while (under.let { it != NO_PLAN && it < word }) {
                    Native.stop(open)
                    wordsSaid.incrementAndGet()
                    afterAWord?.invoke()
                    try {
                        atAWait?.invoke()
                        returned.awaitNanos(SAID_AGAIN_AFTER_NS)
                    } catch (e: InterruptedException) {
                        // The word is said to its end whoever interrupts; passed on after. (A wait that finds its
                        // thread interrupted throws before it lets the gate go: interrupted before each of its
                        // waits, this says its word without a pause, the gate held, and ends at its next look
                        // after the plan is back. See `gate`.)
                        interrupted = true
                    } catch (e: OutOfMemoryError) {
                        // A wait makes a place for its thread, and there was no memory for one: the pause is
                        // kept without a wait, the gate held as by a stop that is interrupted. (A wait finds
                        // that out before it lets the gate go, or as it takes the gate again with others before
                        // it: then the gate is taken first as a free one is, with no place before it, so that
                        // the next word too is said with the gate held.)
                        while (!gate.isHeldByCurrentThread && !gate.tryLock()) LockSupport.parkNanos(SAID_AGAIN_AFTER_NS)
                        LockSupport.parkNanos(SAID_AGAIN_AFTER_NS)
                    }
                }
            }
            if (interrupted) Thread.currentThread().interrupt()
        }
    }

    /**
     * Gives the working memory back (the index made at open stays). False, and nothing done, while a plan is under
     * way or the timetable is closed: stop the plan first, or ask again. It does not wait for a plan, and a plan
     * that begins meanwhile waits for it.
     */
    fun trim(): Boolean {
        if (!planning.tryLock()) return false
        try {
            return read(false) { Native.trim(it) == 1 }
        } finally {
            planning.unlock()
        }
    }

    /**
     * Closes the timetable and lets its file go. The plan under way is told to stop, and this waits (not on the
     * thread that draws) and returns once no call is in the library: after it the file may be replaced. A call that
     * had not reached the library by then returns after the close, as from a closed timetable: a plan that waited
     * its turn says [NoAnswer.CLOSED] and has planned nothing. A second close does nothing. (The word to
     * stop is said again every 20 ms until the plan has ended. Said once it would miss a plan that had just begun,
     * which would then run whole with this close waiting for it: that costs time alone, the close is the same
     * close, and no test sees the difference.)
     *
     * Where memory is short: a close that has begun ends. Its wait for the timetable makes a place for its thread
     * in the timetable's line, and where there is no memory for one it asks without a place, every 20 ms, until
     * nobody reads. Before it has begun there is one place that can need memory, reading whether the timetable
     * is open: an OutOfMemoryError from there reaches the caller, and then nothing is closed and no plan was told
     * to stop. Whether a later close closes it is beyond what this class holds, as an OutOfMemoryError inside the
     * JDK's own locks is: where that reading failed after the lock had counted its hold and before it recorded
     * whose it is, as any call's taking of the timetable can, the hold is never given back, and no close ends.
     */
    override fun close() {
        synchronized(closing) {
            val open = life.read { handle }
            if (open == 0L) return
            closed = true
            val alone = life.writeLock()
            var interrupted = false
            // The word to stop is for the plan that runs when it is said, so it is said again until the plan has
            // ended: one that had just begun when the first word came would otherwise run whole, and this wait
            // with it. (The handle is good here: only a close ends it, and this is the one close.)
            while (true) {
                Native.stop(open)
                try {
                    atAWait?.invoke()
                    if (alone.tryLock(SAID_AGAIN_BY_A_CLOSE_MS, TimeUnit.MILLISECONDS)) break
                } catch (e: InterruptedException) {
                    interrupted = true // a close is finished whoever interrupts it; the word is passed on after
                } catch (e: OutOfMemoryError) {
                    // A wait makes a place for its thread in the timetable's line, and there was no memory for
                    // one: the timetable is asked for as a free one is, with no place, and the pause is kept.
                    // (With no place nothing holds back those who come to read meanwhile: this takes a moment
                    // when nobody reads, and every round asks for its place first.)
                    if (alone.tryLock()) break
                    LockSupport.parkNanos(TimeUnit.MILLISECONDS.toNanos(SAID_AGAIN_BY_A_CLOSE_MS))
                }
            }
            try {
                handle = 0
                Native.close(open)
            } finally {
                alone.unlock()
                if (interrupted) Thread.currentThread().interrupt()
            }
        }
    }

    companion object {
        /**
         * Opens the timetable in the file at [path]. Its checks are made and what the planner needs is worked out
         * once: a moment, and 4 to 6 MB, for a country. Where the library does not load, the file is no timetable
         * it reads, or a plan on it would need more than [bounds] allow, there is none, and [Opened.Refused] says
         * why; nothing is thrown.
         */
        fun open(path: String, bounds: Bounds = Bounds.PHONE): Opened = open(path, bounds, Native.library)

        internal fun open(path: String, bounds: Bounds, library: Library): Opened {
            library.load()?.let { return Opened.Refused(Why.NO_LIBRARY, it) }
            val why = IntArray(1)
            val handle = Native.open(path.toByteArray(Charsets.UTF_8), bounds.memoryMost, why)
            if (handle == 0L) return Opened.Refused(Why.of(why[0]), "reason ${why[0]}")
            return Opened.Open(Timetable(handle, bounds))
        }

        /** No plan's call is in the library ([under]): no count of words is below zero. */
        private const val NO_PLAN = -1L

        /**
         * How long [stop] waits for the plan it told before it tells it again: a millisecond. (The module's tests
         * read it: they keep a plan from the library for a second of these and one more, and the stop goes on.)
         */
        internal const val SAID_AGAIN_AFTER_NS = 1_000_000L

        /** How long [close] waits for the timetable before it says its word to stop again: 20 ms. */
        private const val SAID_AGAIN_BY_A_CLOSE_MS = 20L

        private fun ByteArray?.decoded(): String = if (this == null) "" else String(this, Charsets.UTF_8)
    }
}
