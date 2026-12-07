package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.geo.Shapes
import app.atlas.model.OsmType
import app.atlas.places.Brands
import app.atlas.places.Categories
import app.atlas.places.CompareOp
import app.atlas.places.TagFilter
import app.atlas.places.Text
import app.atlas.places.Units
import app.atlas.providers.OverpassArea
import app.atlas.providers.OverpassQl
import java.text.Normalizer
import java.time.temporal.ChronoUnit
import java.util.Locale

/**
 * Turns a [Query] into Overpass QL for the online, full-planet version of a search: the `{} QL` behind the query
 * builder, and what [OnlineSearch] sends when the downloaded regions are not enough.
 *
 * Conjunctions of tag tests become one statement each (`nwr["amenity"="cafe"]["outdoor_seating"="yes"](bbox)`),
 * disjunctions become unions, "A within d of B" becomes B's set and `(around.near1:d)` on A, "not near" and other
 * negations become set differences. What QL cannot say exactly (opening hours, numbers with units, soft preferences)
 * compiles to a superset that the client checks again: [OnlineSearch] runs the same query over the answer.
 */
object OverpassCompiler {
    /** Keys whose values are often `;` lists, matched by their parts as the offline filters do: TagFilter's list. */
    private val LIST_KEYS = TagFilter.listKeys

    private val NAME_KEYS = "^(name|name:[a-z_-]+|alt_name|old_name|official_name|short_name|loc_name|brand)$"

    /**
     * QL for [query] in [area] (a box, a circle or a corridor; anywhere when null). [me] is the searcher, for
     * "around me" (the area's centre when unknown). The answer holds the results and, so they can be checked and
     * drawn, the places of every "near" clause.
     */
    fun compile(query: Query, area: OverpassArea? = null, me: LatLon? = null, timeoutSeconds: Int = 60): String {
        // an outer sort and count are the client's, which ranks the whole answer and then cuts it: Overpass cuts
        // `out … qt N` in quadtile order, so a count sent kept the server's first N for the client to sort, not the
        // nearest or the tallest N (the reviewer, 18 November 2026)
        var q = query
        while (true) {
            q = when (q) {
                is Query.Sort -> q.query
                is Query.Limit -> q.query
                else -> break
            }
        }
        val c = Compilation(me ?: centreOf(area))
        val result = c.set(q, area, "result")
        val sb = StringBuilder()
        sb.append("[out:json][timeout:").append(timeoutSeconds).append("];\n")
        sb.append(c.body)
        // `bb`: the outline's box (its centre is the pin, as with `center`), so "within 200 m of a park" is measured
        // to the park's edge, as offline
        sb.append('.').append(result).append(" out tags bb qt;\n")
        for (n in c.nearSets) sb.append('.').append(n).append(" out tags bb qt;\n")
        return sb.toString().trimEnd()
    }

    fun compile(query: Query, box: BBox, me: LatLon? = null): String = compile(query, OverpassArea.Box(box), me)

    private fun centreOf(area: OverpassArea?): LatLon? = when (area) {
        is OverpassArea.Box -> area.box.center
        is OverpassArea.Around -> area.center
        is OverpassArea.Along -> area.points[area.points.size / 2]
        null -> null
    }

    /**
     * One alternative of a disjunction: an element type and the filters that all must hold. [pinned] are the tags its
     * equality filters fix (to judge "open" by), and [open] asks for places open at some time.
     */
    private data class Alt(
        val type: String,
        val filters: List<String>,
        val spatial: Boolean,
        val pinned: Map<String, String> = emptyMap(),
        val open: Boolean = false,
    ) {
        fun and(o: Alt): Alt? {
            val t = when {
                type == "nwr" -> o.type
                o.type == "nwr" || o.type == type -> type
                else -> return null
            }
            return Alt(t, filters + o.filters, spatial || o.spatial, o.pinned + pinned, open || o.open)
        }

        /**
         * The filters to send. Opening hours are checked by the client; the server is only asked for them when the
         * kind of place is pinned and is not one that is open whenever its hours are not mapped (toilets, docks, parks).
         */
        fun selectors(): String {
            val all = if (open && needsHours(pinned)) filters + "[${OverpassQl.quote("opening_hours")}]" else filters
            return all.joinToString("")
        }

        companion object {
            val ANY = Alt("nwr", emptyList(), false)

            /** Keys that say what kind of place it is ("sport" does not: a pitch is a leisure, open whenever unmapped). */
            private val KIND_KEYS = setOf("amenity", "shop", "craft", "office", "healthcare", "tourism", "leisure", "club")

            private fun needsHours(pinned: Map<String, String>): Boolean =
                pinned.keys.any { it in KIND_KEYS } && !OfflineEvaluator.usuallyOpen(pinned)
        }
    }

    private class Compilation(val me: LatLon?) {
        val body = StringBuilder()
        val nearSets = ArrayList<String>()
        private var sets = 0
        private var nears = 0
        private var areas = 0
        private val namedAreas = HashMap<String, String>()

        /** Emits statements that leave [q]'s elements in set [name] (a fresh one when null) and returns its name. */
        fun set(q: Query, area: OverpassArea?, name: String? = null): String {
            val target = name ?: "s${++sets}"
            val alts = alts(q, area)
            if (alts != null) {
                emit(alts, area, target)
                return target
            }
            when (q) {
                is Query.And -> {
                    // the parts QL can filter by stay filters; the others become sets to intersect or subtract
                    val filters = ArrayList<Query>()
                    val complex = ArrayList<Query>()
                    val negated = ArrayList<Query>()
                    for (p in q.parts) {
                        val a = alts(p, area)
                        when {
                            p is Query.Not && a == null -> negated += p.part
                            a != null -> filters += p
                            else -> complex += p
                        }
                    }
                    var simple: List<Query> = filters
                    var filterAlts = alts(Query.and(simple), area)
                    if (filterAlts == null) {
                        // together they spell too many alternatives: those with several become sets of their own
                        val (several, one) = simple.partition { (alts(it, area)?.size ?: 0) > 1 }
                        complex += several
                        simple = one
                        filterAlts = alts(Query.and(simple), area) ?: error("single alternatives multiply to one")
                    }
                    val base = if (complex.isEmpty()) {
                        set(Query.and(simple), area, if (negated.isEmpty()) target else null)
                    } else {
                        val parts = complex.map { set(it, area) }
                        val s = if (negated.isEmpty()) target else "s${++sets}"
                        val stmts = filterAlts.map { a -> "${a.type}${parts.joinToString("") { ".$it" }}${a.selectors()}" }
                        statements(stmts, s)
                        s
                    }
                    if (negated.isEmpty()) return rename(base, target)
                    val minus = negated.map { set(Query.and(it), area) }
                    body.append("(.").append(base).append(";")
                    for (m in minus) body.append(" - .").append(m).append(";")
                    body.append(")->.").append(target).append(";\n")
                    return target
                }
                is Query.Or -> {
                    val parts = q.parts.map { set(it, area) }
                    body.append("(").append(parts.joinToString(" ") { ".$it;" }).append(")->.").append(target).append(";\n")
                    return target
                }
                is Query.Not -> {
                    // everything in the area but the part
                    val all = set(Query.All, area)
                    val part = set(q.part, area)
                    body.append("(.").append(all).append("; - .").append(part).append(";)->.").append(target).append(";\n")
                    return target
                }
                is Query.Near -> {
                    val subject = set(q.subject, area)
                    val near = nearSet(q.other, area, q.maxDistance)
                    body.append("nwr.").append(subject).append("(around.").append(near).append(":").append(num(q.maxDistance)).append(")->.").append(target).append(";\n")
                    return target
                }
                is Query.NotNear -> {
                    val subject = set(q.subject, area)
                    val near = nearSet(q.other, area, q.minDistance)
                    val close = "s${++sets}"
                    body.append("nwr.").append(subject).append("(around.").append(near).append(":").append(num(q.minDistance)).append(")->.").append(close).append(";\n")
                    body.append("(.").append(subject).append("; - .").append(close).append(";)->.").append(target).append(";\n")
                    return target
                }
                is Query.Inside -> {
                    // what lies in the containers' areas, and what lies at their outlines (a point, an area Overpass
                    // has none for); the containers come along for the client's check
                    val subject = set(q.subject, area)
                    val containers = nearSet(q.container, area, INSIDE_AROUND_M)
                    val inArea = "in${++areas}"
                    body.append(".").append(containers).append(" map_to_area->.").append(inArea).append(";\n")
                    body.append("(nwr.").append(subject).append("(area.").append(inArea).append("); nwr.").append(subject)
                        .append("(around.").append(containers).append(":").append(num(INSIDE_AROUND_M)).append(");)->.").append(target).append(";\n")
                    return target
                }
                is Query.Contains -> {
                    // every subject in the area, with the parts for the client to place inside them
                    nearSet(q.part, area, 0.0)
                    return set(q.subject, area, target)
                }
                is Query.Sort -> return set(q.query, area, target)
                is Query.Limit -> return set(q.query, area, target)
                is Query.Tags -> return set(lift(q.filter), area, target)
                is Query.Category -> return set(categoryFilter(q.id)?.let { lift(it) } ?: Query.Or(emptyList()), area, target)
                else -> error("cannot compile $q")
            }
        }

        private fun rename(from: String, to: String): String {
            if (from == to) return to
            body.append(".").append(from).append("->.").append(to).append(";\n")
            return to
        }

        private fun emit(alts: List<Alt>, area: OverpassArea?, target: String) {
            val stmts = alts.map { a ->
                val spatial = if (a.spatial || area == null) "" else area.clause()
                val selectors = a.selectors() + spatial
                // Overpass refuses a statement with no condition at all ("everything on the planet")
                require(selectors.isNotEmpty()) { "A query that does not narrow by any tag needs an area" }
                a.type + selectors
            }
            statements(stmts, target)
        }

        private fun statements(stmts: List<String>, target: String) {
            if (stmts.isEmpty()) {
                // nothing can match: an empty set
                body.append("node(id:0)->.").append(target).append(";\n")
            } else if (stmts.size == 1) {
                body.append(stmts[0]).append("->.").append(target).append(";\n")
            } else {
                body.append("(\n")
                for (s in stmts) body.append("  ").append(s).append(";\n")
                body.append(")->.").append(target).append(";\n")
            }
        }

        private val nearNames = HashMap<Pair<Query, OverpassArea?>, String>()

        /**
         * The places of a "near" clause, in the area grown by its distance; kept for the output. Asked again for the
         * same places (the parts of a conjunction are tried more than once), it is the same set.
         */
        private fun nearSet(q: Query, area: OverpassArea?, metres: Double): String {
            val grown = grow(area, metres)
            return nearNames.getOrPut(q to grown) {
                val name = "near${++nears}"
                set(q, grown, name)
                nearSets += name
                name
            }
        }

        /**
         * A comparison's other place among the places that say its measure, which alone can be compared: a statement for
         * each key the client reads (OfflineEvaluator's measure), each with the name's filters, so that the server is not
         * asked for every name in a box 100 km across (Search's S5).
         */
        private fun measured(q: Query.Than): Query =
            Query.and(Query.or((THAN_MEASURE_KEYS[q.key] ?: listOf(q.key)).map { Query.Tags(TagFilter.Has(it)) }), q.other)

        private fun grow(area: OverpassArea?, metres: Double): OverpassArea? = when (area) {
            is OverpassArea.Box -> OverpassArea.Box(area.box.buffer(metres))
            is OverpassArea.Around -> OverpassArea.Around(area.center, area.metres + metres)
            is OverpassArea.Along -> OverpassArea.Along(area.points, area.metres + metres)
            null -> null
        }

        /** [q] as alternatives of filter chains, or null when it needs set algebra. */
        fun alts(q: Query, area: OverpassArea?): List<Alt>? = when (q) {
            is Query.Tags -> filterAlts(q.filter)
            // an unknown category finds nothing; a rule filters cannot say needs set algebra (null)
            is Query.Category -> categoryFilter(q.id).let { f -> if (f == null) emptyList() else filterAlts(f) }
            is Query.Brand -> {
                val b = Brands.byId(q.id)
                if (b == null) emptyList() else listOfNotNull(
                    b.wikidata?.let { Alt("nwr", listOf("[${OverpassQl.quote("brand:wikidata")}=${OverpassQl.quote(it)}]"), false) },
                    Alt("nwr", listOf("[${OverpassQl.quote("brand")}=${OverpassQl.quote(b.brand)}]"), false),
                )
            }
            is Query.Name -> listOf(Alt("nwr", nameWords(q.text).map { w -> "[~${OverpassQl.quote(NAME_KEYS)}~${OverpassQl.quote(w)},i]" }, false))
            // checked by the client; see Alt.selectors for when the server is asked for opening hours
            is Query.OpenAt, is Query.ClosedOn -> listOf(Alt("nwr", emptyList(), false, open = true))
            is Query.Type -> listOf(Alt(typeName(q.type), emptyList(), false))
            is Query.Id -> listOf(Alt(typeName(q.id.type), listOf("(id:${q.id.id})"), false))
            is Query.Newer -> listOf(Alt("nwr", listOf("(newer:${OverpassQl.quote(q.since.truncatedTo(ChronoUnit.SECONDS).toString())})"), false))
            is Query.Within -> {
                val c = q.center ?: me
                if (c == null) listOf(Alt.ANY) else listOf(Alt("nwr", listOf(OverpassArea.Around(c, q.radius).clause()), true))
            }
            is Query.InArea -> {
                val b = q.bbox
                when {
                    b != null -> listOf(Alt("nwr", listOf(OverpassArea.Box(b).clause()), true))
                    // the searcher's town, quarter or centre, unresolved: the search area stands for it
                    q.name!!.startsWith("@") -> listOf(Alt.ANY)
                    else -> listOf(Alt("nwr", listOf("(area.${namedArea(q.name!!)})"), true))
                }
            }
            is Query.AlongRoute -> {
                val line = if (q.line.size > 2) Shapes.simplify(q.line, q.maxDetourM / 4) else q.line
                listOf(Alt("nwr", listOf(OverpassArea.Along(line, q.maxDetourM).clause()), true))
            }
            is Query.Near -> {
                // the subject first, so a chain's near sets come out in the order they were written
                val subject = alts(q.subject, area)
                if (subject == null) null else {
                    val near = nearSet(q.other, area, q.maxDistance)
                    subject.map { it.copy(filters = it.filters + "(around.$near:${num(q.maxDistance)})") }
                }
            }
            is Query.Prefer, Query.All -> listOf(Alt.ANY)
            // checked by the client over what the rest finds: a want keeps what does not say, a rating is not in the map
            is Query.Want, is Query.Rated -> listOf(Alt.ANY)
            // the measure is checked by the client against the other place's, which must be in the answer: fetched
            // in the area grown by a town's reach, as it often lies outside the area searched ("taller than the Dom")
            is Query.Than -> { nearSet(measured(q), area, THAN_REACH_M); listOf(Alt.ANY) }
            is Query.ChangesAt -> listOf(Alt("nwr", listOf("[${OverpassQl.quote("opening_hours")}]"), false))
            is Query.Coloured -> listOf(Alt("nwr", listOf("[~${OverpassQl.quote("^(colour|building:colour|roof:colour)$")}~${OverpassQl.quote(".")}]"), false))
            // containment needs set algebra (see set)
            is Query.Inside, is Query.Contains -> null
            is Query.And -> {
                var acc: List<Alt>? = listOf(Alt.ANY)
                for (p in q.parts) {
                    val a = alts(p, area) ?: return null
                    acc = acc!!.flatMap { x -> a.mapNotNull { y -> x.and(y) } }
                    if (acc.size > MAX_ALTERNATIVES) return null
                }
                acc
            }
            is Query.Or -> q.parts.flatMap { alts(it, area) ?: return null }.takeIf { it.size <= MAX_ALTERNATIVES }
            is Query.Not -> when (val p = q.part) {
                is Query.Tags -> filterAlts(TagFilter.Not(p.filter))
                is Query.Category -> categoryFilter(p.id)?.let { filterAlts(TagFilter.Not(it)) }
                is Query.OpenAt, is Query.Prefer, is Query.Want, is Query.Rated, is Query.ChangesAt, is Query.Coloured, is Query.ClosedOn -> listOf(Alt.ANY)
                is Query.Than -> { nearSet(measured(p), area, THAN_REACH_M); listOf(Alt.ANY) }
                // "not in the centre" nobody could find narrows nothing
                is Query.InArea -> if (p.bbox == null && p.name?.startsWith("@") == true) listOf(Alt.ANY) else null
                else -> null
            }
            is Query.NotNear -> null
            is Query.Sort -> alts(q.query, area)
            is Query.Limit -> alts(q.query, area)
        }

        private fun namedArea(name: String): String = namedAreas.getOrPut(name) {
            val set = "area${++areas}"
            body.append("area[${OverpassQl.quote("name")}=${OverpassQl.quote(name)}][${OverpassQl.quote("boundary")}=${OverpassQl.quote("administrative")}]->.").append(set).append(";\n")
            set
        }

        private fun filterAlts(f: TagFilter): List<Alt>? = when (f) {
            is TagFilter.Has -> one("[${OverpassQl.quote(f.key)}]")
            is TagFilter.Equals -> listOf(Alt("nwr", listOf(equals(f.key, f.value)), false, mapOf(f.key to f.value)))
            is TagFilter.NotEquals -> one("[${OverpassQl.quote(f.key)}!=${OverpassQl.quote(f.value)}]")
            is TagFilter.Matches -> one(matches(f.key, f.pattern, f.negate))
            is TagFilter.KeyMatches -> one("[~${OverpassQl.quote(f.keyPattern)}~${OverpassQl.quote(f.valuePattern ?: ".")},i]")
            // some key of the glob's; what it must say is checked offline on what comes back
            is TagFilter.AnyKey -> one("[~${OverpassQl.quote(f.keyPattern)}~\".\"]")
            is TagFilter.Compare -> {
                val base = Units.toBase(f.value, f.unit).value
                val t = "t[${OverpassQl.quote(f.key)}]"
                listOf(Alt("nwr", listOf("[${OverpassQl.quote(f.key)}]", "(if: !is_number($t) || number($t) ${op(f.op)} ${num(base)})"), false))
            }
            is TagFilter.And -> {
                var acc: List<Alt>? = listOf(Alt.ANY)
                for (p in f.parts) {
                    val a = filterAlts(p) ?: return null
                    acc = acc!!.flatMap { x -> a.mapNotNull { y -> x.and(y) } }
                    if (acc.size > MAX_ALTERNATIVES) return null
                }
                acc
            }
            is TagFilter.Or -> f.parts.flatMap { filterAlts(it) ?: return null }.takeIf { it.size <= MAX_ALTERNATIVES }
            is TagFilter.Not -> when (val p = f.part) {
                is TagFilter.Has -> one("[!${OverpassQl.quote(p.key)}]")
                is TagFilter.Equals -> one("[${OverpassQl.quote(p.key)}!=${OverpassQl.quote(p.value)}]")
                is TagFilter.NotEquals -> one(equals(p.key, p.value))
                is TagFilter.Matches -> one(matches(p.key, p.pattern, !p.negate))
                is TagFilter.Not -> filterAlts(p.part)
                is TagFilter.Or -> filterAlts(TagFilter.And(p.parts.map { TagFilter.Not(it) }))
                else -> null
            }
            TagFilter.All -> listOf(Alt.ANY)
        }

        private fun one(filter: String) = listOf(Alt("nwr", listOf(filter), false))

        private fun equals(key: String, value: String): String =
            if (key in LIST_KEYS) "[${OverpassQl.quote(key)}~${OverpassQl.quote(listPattern(regexLiteral(value)))}]"
            else "[${OverpassQl.quote(key)}=${OverpassQl.quote(value)}]"

        /**
         * A regex test; on a list key an anchored list of words (`^(pizza|pasta)$`) must match one part, as offline:
         * "italian;pizza" has pizza.
         */
        private fun matches(key: String, pattern: String, negate: Boolean): String {
            val words = if (key in LIST_KEYS) OfflineEvaluator.literals(pattern) else null
            val p = words?.let { w -> listPattern(w.joinToString("|", "(", ")") { regexLiteral(it) }) } ?: pattern
            return "[${OverpassQl.quote(key)}${if (negate) "!~" else "~"}${OverpassQl.quote(p)},i]"
        }

        private fun listPattern(alternatives: String) = "(^|;)\\s*$alternatives\\s*(;|$)"
    }

    private const val MAX_ALTERNATIVES = 32

    /**
     * How far beyond the area searched the other place of a comparison is fetched ("taller than the Dom" asked in
     * Amsterdam): offline it is looked for anywhere; online a name over the planet is too dear, 50 km takes a region.
     */
    private const val THAN_REACH_M = 50_000.0

    /** The keys a comparison's measure is read from (OfflineEvaluator's `measure`); any other key is its own. */
    private val THAN_MEASURE_KEYS = mapOf(
        "height" to listOf("height", "building:height", "building:levels"),
        "start_date" to listOf("start_date", "building:start_date"),
    )

    /** How far from a container's outline a place counts as at it, online (a point container, a mall without an area). */
    private const val INSIDE_AROUND_M = 25.0

    /** A tag filter's own and/or/not as query nodes, so set algebra can take over where filter chains cannot. */
    private fun lift(f: TagFilter): Query = when (f) {
        is TagFilter.And -> Query.And(f.parts.map { lift(it) })
        is TagFilter.Or -> Query.Or(f.parts.map { lift(it) })
        is TagFilter.Not -> Query.Not(lift(f.part))
        else -> Query.Tags(f)
    }

    /** What a category asks for: its own places and those of other kinds behind its door (a kiosk that takes the post in Post). */
    private fun categoryFilter(id: String): TagFilter? {
        val c = Categories.byId(id) ?: return null
        if (!c.isGroup) return c.door
        val rules = Categories.children(id).mapNotNull { it.door }
        return if (rules.isEmpty()) null else TagFilter.or(*rules.toTypedArray())
    }

    private fun typeName(t: OsmType) = when (t) {
        OsmType.NODE -> "node"
        OsmType.WAY -> "way"
        OsmType.RELATION -> "relation"
    }

    private fun op(o: CompareOp) = o.symbol

    /**
     * A name as the server can look for it, as close to the offline match as a regex comes: a filter a word, so the
     * words are found in any order (on one name key or another), and each letter with its accents and either case
     * ("cafe de jaren" finds "Café de Jaren", "Muller" "Müller", "strasse" "Straße"). The text is walked as typed, not
     * as folded: a Latin, Greek or Cyrillic letter becomes its letters with marks, and everything else is sent as it is
     * written, so a Hangul syllable, a voiced kana or a Thai or Hindi vowel sign reaches the server whole. Words of one
     * Latin, Greek or Cyrillic letter ("'t Smalle") narrow nothing and are left out; a digit is kept ("Bar 1"). What
     * else the offline match forgives (a near spelling, the street, the operator) the server cannot, and the client
     * checks the answer as it does offline ([OfflineEvaluator]). The accents are alternatives, not a bracket, so a
     * server that reads its regex by bytes finds them too. What has no row goes exactly as typed, neither lower-cased nor
     * recomposed, so a server whose case folding knows ASCII alone finds "Երևան" typed as it is spelled (the search
     * maintainer, 19 November); only a letter of the three alphabets with the marks typed after it is recomposed, for its
     * row. Words that are all of one letter go as their rows one after the other ("c a" finds "C&A").
     */
    internal fun nameWords(text: String): List<String> {
        val typed = text.split(NOT_WORD).filter { it.isNotEmpty() }
        if (typed.isEmpty()) return listOf(regexLiteral(text.trim()))
        // "C&A", "Q-Park", "E.ON": a piece of one letter that touches its neighbour through signs alone, no space typed,
        // is one word with it, the signs as typed, so that it narrows (Search's S4); an apostrophe joins nothing, as
        // names write it in several ways ("l'opéra", "'t Smalle")
        val words = ArrayList<String>()
        for (chunk in text.split(SPACE)) {
            val pieces = PIECE.findAll(chunk).toList()
            var k = 0
            while (k < pieces.size) {
                var e = k
                while (e + 1 < pieces.size && chunk.substring(pieces[e].range.last + 1, pieces[e + 1].range.first).none { it in APOSTROPHES }) e++
                val group = pieces.subList(k, e + 1)
                if (group.size > 1 && group.any { !kept(it.value) }) {
                    words += buildString {
                        for ((g, p) in group.withIndex()) {
                            if (g > 0) append(regexLiteral(chunk.substring(group[g - 1].range.last + 1, p.range.first)))
                            append(word(p.value))
                        }
                    }
                } else for (p in group) if (kept(p.value)) words += word(p.value)
                k = e + 1
            }
        }
        if (words.isEmpty()) return listOf(typed.joinToString(".*") { word(it) })
        return words.distinct()
    }

    /** A piece that narrows by itself: two letters, a number of any kind, or a letter of another script. */
    private fun kept(w: String): Boolean =
        w.codePoints().filter { Character.isLetter(it) }.count() >= 2 || NUMBER.containsMatchIn(w) || w.any { it.isLetter() && !alphabetic(it) }

    private val SPACE = Regex("\\s+")
    private val PIECE = Regex("[\\p{L}\\p{N}\\p{M}]+")
    private const val APOSTROPHES = "'\u2019\u2018\u02BC`\u00B4"

    /** One word as the server looks for it: each letter of the three alphabets as its row, anything else as typed. */
    private fun word(w: String): String = buildString {
        var i = 0
        while (i < w.length) {
            // a letter and the marks typed after it ("e" and a combining acute are "é")
            var j = i + 1
            while (j < w.length && isMark(w[j])) j++
            if (j == i + 1 && i + 1 < w.length && (i + 2 >= w.length || !isMark(w[i + 2]))) {
                val pair = PAIRS[w.substring(i, i + 2).lowercase()]
                if (pair != null) { append(pair); i += 2; continue }
            }
            val unit = w.substring(i, j)
            val one = (if (j > i + 1 && alphabetic(w[i])) Normalizer.normalize(unit, Normalizer.Form.NFC) else unit).singleOrNull()
            val row = one?.let { JOINED[it.lowercaseChar()] ?: rowOf(it) }
            if (row != null) append(row)
            else for (k in i until j) w[k].let { c -> append(if (c.isLetterOrDigit() || isMark(c)) c.toString() else regexLiteral(c.toString())) }
            i = j
        }
    }

    private fun isMark(c: Char): Boolean = Character.getType(c).let {
        it == Character.NON_SPACING_MARK.toInt() || it == Character.COMBINING_SPACING_MARK.toInt() || it == Character.ENCLOSING_MARK.toInt()
    }

    private val NUMBER = Regex("\\p{N}")

    /** What is neither a letter, a digit nor a mark: a Thai or Hindi word holds its vowel signs and tone marks. */
    private val NOT_WORD = Regex("[^\\p{L}\\p{N}\\p{M}]+")

    private val ALPHABETS = listOf('A'.code..'Z'.code, 'a'.code..'z'.code, 0x00C0..0x024F, 0x0370..0x03FF, 0x0400..0x04FF, 0x1E00..0x1EFF)

    private fun alphabetic(c: Char): Boolean = ALPHABETS.any { c.code in it }

    /**
     * Each letter the offline match folds to ([Text.fold], which the stores' names are folded by), with every letter
     * it folds from, both cases: the Latin, Greek and Cyrillic letters with marks ("ő", "ț", "ή", "й"), so a name
     * typed as it is spelled is found as before, and one typed without its marks too; and the letters folded by name,
     * not by their marks ("đ" with "d": "dakovo" finds "Đakovo", Search's N1; "ı" with "i": "kadikoy" finds
     * "Kadıköy"; "ſ" with "s"). A letter that folds to two ("ǆ" to "dz") keeps the row of its own cases.
     */
    private val ACCENTED: Map<Char, String> = run {
        val forms = HashMap<Char, MutableSet<Char>>()
        for (range in ALPHABETS) for (cp in range) {
            val ch = cp.toChar()
            if (!ch.isLetter()) continue
            keyOf(ch)?.let { forms.getOrPut(it) { sortedSetOf() } += ch }
        }
        forms.getValue('i') += listOf('ı', 'İ')
        forms.filterValues { it.size > 1 }.mapValues { (_, all) -> all.joinToString("|", "(", ")") }
    }

    /** The letter [c] folds to offline, or for one that folds to two, the one [Words.fold] keeps it as. */
    private fun keyOf(c: Char): Char? = Text.fold(c.toString()).singleOrNull() ?: Words.fold(c.toString()).singleOrNull()

    /** The row of a letter of the three alphabets as typed ("é" and "e" alike), or null for any other character. */
    private fun rowOf(c: Char): String? = if (!alphabetic(c)) null else keyOf(c)?.let { ACCENTED[it] }

    /**
     * Two letters that are also one ("ss" and "ß", "ae" and "æ", "oe" and "œ"): either the two, each with its own
     * accents ("citroen" finds "Citroën", "michael" "Michaël"), or the one.
     */
    private val PAIRS: Map<String, String> = run {
        fun r(c: Char) = ACCENTED.getValue(c)
        mapOf("ss" to "(${r('s')}${r('s')}|ß|ẞ)", "ae" to "(${r('a')}${r('e')}|æ|Æ)", "oe" to "(${r('o')}${r('e')}|œ|Œ)")
    }

    /** The one letter typed for two: as its pair. */
    private val JOINED: Map<Char, String> = mapOf('ß' to PAIRS.getValue("ss"), 'æ' to PAIRS.getValue("ae"), 'œ' to PAIRS.getValue("oe"))

    private fun regexLiteral(s: String): String = s.replace(Regex("""[.*+?^${'$'}()\[\]{}|\\]""")) { "\\" + it.value }

    private fun num(v: Double): String = String.format(Locale.ROOT, "%.7f", v).trimEnd('0').trimEnd('.')
}
