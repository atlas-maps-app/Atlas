package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.places.Category
import app.atlas.providers.OverpassElement
import androidx.sqlite.SQLiteStatement
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.security.MessageDigest

/**
 * What a store holds, held by a hash (the reviewer, 18 November, finding 7): fixed places in, every table's rows out in
 * a fixed order, the text indexes by their words and the rows that hold each, and their SHA-256 pinned beside
 * [StoreSchema.VERSION] in [StoreSchema.BYTES]. A change of what the writer puts in a store (the lookup keys and the
 * longest value held by its id, how a category is kept, the fold, the importance, the kind tokens, the brands, the
 * boxes, the outlines' and paths' encoding) changes the hash, and asks for a new VERSION: the old stores are then
 * refused and taken again, where today they would answer by the old rules and nothing would say so.
 *
 * Not what the tables of the day put in a store (the app maintainer, 30 November, round 1e's points 1 and 2):
 * - The places are filed under rules of the test's own ([OWN]), by category ids that `categories.json` never names.
 *   So the category column, its lookup and stat rows under [StoreSchema.CATEGORY_KEY] and its `_c` tokens are pinned,
 *   by rules that never change, and `categories.json` reaches none of them. A store is filed anew when its filing's
 *   fingerprint changes (what is no place, and each leaf's id, rule, symbol and names: [Filing], [StoreRefile]), not
 *   on any change of `categories.json`: a colour or a family's name changes nothing.
 * - The dictionary's strings, keys and values, are dumped by their text, not their ids, wherever an id stands (the
 *   place's columns, its tags' keys and values, the lookup and stat rows' keys and values, the streets, the kind
 *   tokens): a string interned or not before another (a symbol two places share, or no longer share, after a
 *   `kinds.tsv` edit) moves no other's row. The ids OSM's commonest keys and values are seeded with are pinned by id,
 *   as they never move; a pseudo-key ([StoreSchema.CATEGORY_KEY] and the like) is its number.
 * - A place's symbol (`kinds.tsv`, `symbols.json`) is left out, with the dictionary's strings that are only symbols.
 *   For a place whose preset the kinds draw, the reader takes the symbol from the tables of the day; any other place
 *   shows the symbol stored when it was written, and nothing files it anew for `symbols.json`.
 * - The typo vocabulary keeps its tables' shape and the words of the places' own names and tags; what the kinds'
 *   names add (`kind_names.tsv`, the presets' translated names, the cuisines' names) is taken out.
 *
 * So a change of `kinds.tsv`, `symbols.json`, `kind_names.tsv`, the presets' names or `categories.json` alone never
 * reaches this test. And the hash's rule ([StoreSchema.BYTES] says the same): a change of the writer brings a new
 * [StoreSchema.VERSION] and its hash in the writer's own commit, and touches no older version's line; a version's hash
 * that is already pinned changes only where this dump itself changed, in a commit that touches nothing else under
 * `search/src/main`. A commit that changes the writer and an old version's hash both makes every phone's store answer
 * by rules it was not written with.
 *
 * The rows, not the file: SQLite's pages and FTS5's segments may differ between two SQLite builds with the same rows.
 */
class StoreBytesTest {
    @get:Rule
    val tmp = TemporaryFolder()

    private fun node(id: Long, lat: Double, lon: Double, vararg tags: Pair<String, String>) =
        OverpassElement(OsmType.NODE, id, mapOf(*tags), lat, lon)

    /** A store filed under the test's own rules, made fresh in its own file. */
    private fun store(name: String): PlaceStore = PlaceStore.open(tmp.newFile("$name.db").also { it.delete() }, OWN, refile = false)

    /** The fixed places: written here, so no fixture's change moves the hash. */
    private fun write(s: PlaceStore) = s.writer(regionName = "Pinned", country = "NL").use { w ->
        // a city (importance), names in languages
        w.add(node(1, 52.3728, 4.8936, "place" to "city", "name" to "Amsterdam", "name:fr" to "Amsterdam", "name:de" to "Amsterdam",
            "population" to "931298", "wikidata" to "Q727", "wikipedia" to "nl:Amsterdam"))
        // a café with a ; list and an address, a shop of a brand, a station
        w.add(node(2, 52.3745, 4.8838, "amenity" to "cafe", "name" to "Café 't Smalle", "cuisine" to "coffee_shop;cake",
            "outdoor_seating" to "yes", "opening_hours" to "Mo-Su 10:00-01:00", "addr:street" to "Egelantiersgracht", "addr:housenumber" to "12"))
        w.add(node(3, 52.3760, 4.8850, "shop" to "supermarket", "brand" to "Albert Heijn", "brand:wikidata" to "Q1653985", "name" to "Albert Heijn"))
        w.add(node(4, 52.3789, 4.9003, "railway" to "station", "public_transport" to "station", "name" to "Amsterdam Centraal", "operator" to "NS"))
        // a restaurant with three cuisines, a value held by its id of 31 to 40 letters, one too long to be, an edit time
        w.add(OverpassElement(OsmType.NODE, 5, mapOf("amenity" to "restaurant", "name" to "De Kas", "cuisine" to "italian;pizza;vegan",
            "memorial" to "a_kind_of_memorial_of_thirty_six_ch", "denomination" to "a_denomination_written_out_at_length_beyond_forty_letters"),
            52.3550, 4.9200, timestamp = "2026-10-01T12:00:00Z"))
        // an area with its box (a park), its outline with a hole and its paths; a church with its tower's height
        w.add(OverpassElement(OsmType.WAY, 10, mapOf("leisure" to "park", "name" to "Vondelpark", "wheelchair" to "yes"),
            center = LatLon(52.3580, 4.8686), bounds = BBox(4.8580, 52.3550, 4.8820, 52.3620)))
        w.putOutline(OsmId(OsmType.WAY, 10), listOf(
            intArrayOf(523550000, 48580000, 523550000, 48820000, 523620000, 48820000, 523620000, 48580000, 523550000, 48580000),
            intArrayOf(523570000, 48650000, 523600000, 48650000, 523600000, 48700000, 523570000, 48650000),
        ), listOf(false, true))
        w.putPaths(OsmId(OsmType.WAY, 10), listOf(
            intArrayOf(523555000, 48590000, 523580000, 48680000, 523610000, 48810000),
            intArrayOf(523560000, 48800000, 523615000, 48600000),
        ), 2.0)
        w.add(OverpassElement(OsmType.WAY, 11, mapOf("amenity" to "place_of_worship", "religion" to "christian", "building" to "church",
            "name" to "Westerkerk", "height" to "85"), center = LatLon(52.3745, 4.8838), bounds = BBox(4.8832, 52.3742, 4.8845, 52.3749)))
        // a relation whose box goes round the world from a pin in the east (round 1d, 12)
        w.add(OverpassElement(OsmType.RELATION, 12, mapOf("type" to "boundary", "boundary" to "national_park", "name" to "Wide East"),
            center = LatLon(60.0, 100.0), bounds = BBox(-180.0, 41.0, 180.0, 82.0)))
        // a place of a provider's
        w.add(Place(null, LatLon(52.3700, 4.8900), mapOf("amenity" to "charging_station", "name" to "Hub"), source = "ocm",
            extra = mapOf("rating" to "4.5")))
        // address points under their streets, one twice
        for (hn in listOf("261", "263", "263-H", "265")) {
            w.add(node(100 + hn.hashCode().toLong().and(0xffff), 52.3752, 4.8840, "addr:street" to "Prinsengracht", "addr:housenumber" to hn,
                "addr:postcode" to "1016 GV", "addr:city" to "Amsterdam"))
        }
        w.add(node(200, 52.3760, 4.8850, "addr:place" to "Westermarkt", "addr:housenumber" to "8", "addr:city" to "Amsterdam"))
        w.add(node(201, 52.37601, 4.88501, "addr:place" to "Westermarkt", "addr:housenumber" to "8", "addr:city" to "Amsterdam", "entrance" to "yes"))
        // trees
        w.add(node(300, 52.3746, 4.8839, "natural" to "tree", "leaf_type" to "broadleaved", "genus" to "Ulmus", "height" to "12.5 m"))
        w.add(node(301, 52.3747, 4.8837, "natural" to "tree", "leaf_type" to "needleleaved"))
        w.finish()
    }

    /**
     * Each table's dump, by name: its columns, then its rows in order, a dictionary id given as the string it stands for
     * ('text'); a text index's words, each with the rows that hold it.
     */
    private fun dump(s: PlaceStore): Map<String, String> = s.locked {
        val out = sortedMapOf<String, String>()
        val values = HashMap<Long, String>()
        s.stmt("SELECT id, v FROM tagvalue") { st -> while (st.step()) values[st.getLong(0)] = st.getText(1) }
        val keys = HashMap<Long, String>()
        s.stmt("SELECT id, k FROM tagkey") { st -> while (st.step()) keys[st.getLong(0)] = st.getText(1) }
        val symbols = s.stmt("SELECT DISTINCT symbol FROM place") { st -> buildSet { while (st.step()) add(st.getLong(0)) } }
        val used = HashSet<Long>()
        fun value(id: Long): String = if (id <= 0) id.toString() else { used += id; "'" + (values[id] ?: "?$id") + "'" }
        fun key(id: Long): String = if (id <= 0) id.toString() else "'" + (keys[id] ?: "?$id") + "'"
        // a tags blob as it is held: each tag's key by its string, then its value by its string or inline with its length
        fun tags(blob: ByteArray): String {
            val src = ByteSource(blob)
            val parts = ArrayList<String>()
            while (src.hasMore) {
                val k = src.varint()
                val code = src.varint()
                parts += if (code and 1L == 1L) "${key(k)}=${code ushr 1}:'${src.string((code ushr 1).toInt())}'" else "${key(k)}=#${value(code ushr 1)}"
            }
            return parts.joinToString(" ")
        }
        fun token(term: String): String = KIND_TOKEN.matchEntire(term)?.let { m -> m.groupValues[1] + value(m.groupValues[2].toLong()) } ?: term
        for (t in StoreSchema.TABLES + "meta") {
            if (t == "tagkey" || t == "tagvalue" || t == "word" || t == "gram") continue
            out[t] = if (t.endsWith("_fts")) {
                s.exec("CREATE VIRTUAL TABLE IF NOT EXISTS temp.v_$t USING fts5vocab(main, $t, 'row')")
                val words = s.stmt("SELECT term FROM temp.v_$t ORDER BY term") { st -> buildList { while (st.step()) add(st.getText(0)) } }
                words.map { w ->
                    val rows = s.stmt("SELECT rowid FROM $t WHERE $t MATCH ?1 ORDER BY rowid") { st ->
                        st.bindText(1, "\"" + w.replace("\"", "\"\"") + "\"")
                        buildList { while (st.step()) add(st.getLong(0)) }
                    }
                    "${token(w)} ${rows.joinToString(",")}"
                }.sorted().joinToString("\n")
            } else {
                // the import's time is no part of what a store says; a place's symbol is the tables' of the day (above)
                val where = if (t == "meta") " WHERE key <> 'imported'" else ""
                val cols = s.stmt("SELECT * FROM $t LIMIT 0") { st -> (0 until st.getColumnCount()).map { st.getColumnName(it) } }
                val rows = s.stmt("SELECT * FROM $t$where") { st ->
                    buildList {
                        while (st.step()) add(cols.indices.joinToString("|") { i ->
                            val c = "$t.${cols[i]}"
                            when {
                                st.isNull(i) -> "null"
                                c == "place.symbol" -> "(a symbol)"
                                c in BLOBS -> tags(st.getBlob(i))
                                c in KEYS -> key(st.getLong(i))
                                c in VALUES -> value(st.getLong(i))
                                else -> cell(st, i)
                            }
                        })
                    }
                }
                (listOf(cols.joinToString("|")) + rows.sorted()).joinToString("\n")
            }
        }
        // the dictionary: the seeded ids by id, the rest by their strings, but the values that are only symbols
        val seededKeys = Dictionaries.COMMON_KEYS.size.toLong()
        out["tagkey"] = (keys.filterKeys { it <= seededKeys }.toSortedMap().map { (id, k) -> "$id|'$k'" } +
            keys.filterKeys { it > seededKeys }.values.sorted().map { "'$it'" }).joinToString("\n")
        val seeded = Dictionaries.COMMON_VALUES.size.toLong()
        out["tagvalue"] = (values.filterKeys { it <= seeded }.toSortedMap().map { (id, v) -> "$id|'$v'" } +
            values.filterKeys { it > seeded && (it !in symbols || it in used) }.values.sorted().map { "'$it'" }).joinToString("\n")
        // the vocabulary: the words of the places' own names and tags, in the order of their ids, each with the places
        // that use it; what the kinds' names add is taken out
        val kinds = s.kindWords().vocabulary
        val words = s.stmt("SELECT id, w, n FROM word ORDER BY id") { st -> buildList { while (st.step()) add(Triple(st.getLong(0), st.getText(1), st.getLong(2))) } }
        val own = words.mapNotNull { (id, w, n) -> (n - (kinds[w] ?: 0L)).takeIf { it > 0 }?.let { id to "$w $it" } }.toMap()
        out["word"] = own.values.joinToString("\n")
        out["gram"] = s.stmt("SELECT g, words FROM gram ORDER BY g") { st ->
            buildList {
                while (st.step()) {
                    val src = ByteSource(st.getBlob(1))
                    var id = 0L
                    val held = ArrayList<String>()
                    while (src.hasMore) { id += src.varint(); own[id]?.let { held += it.substringBefore(' ') } }
                    if (held.isNotEmpty()) add("${st.getLong(0)} ${held.joinToString(",")}")
                }
            }
        }.joinToString("\n")
        out
    }

    /** A column's value as text, typed. */
    private fun cell(st: SQLiteStatement, i: Int): String = when (st.getColumnType(i)) {
        androidx.sqlite.SQLITE_DATA_BLOB -> "x" + st.getBlob(i).joinToString("") { "%02x".format(it) }
        androidx.sqlite.SQLITE_DATA_INTEGER -> st.getLong(i).toString()
        androidx.sqlite.SQLITE_DATA_FLOAT -> st.getDouble(i).toString()
        else -> "'" + st.getText(i) + "'"
    }

    private fun sha(text: String) = MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }

    @Test
    fun aStoresRowsAreTheOnesItsVersionWasPinnedWith() {
        val tables = store("pinned").use { s -> write(s); dump(s) }
        val hash = sha(tables.entries.joinToString("\n\n") { (t, d) -> "$t\n$d" })
        assertEquals("the newest pinned version is this Atlas's", StoreSchema.VERSION, StoreSchema.BYTES.keys.max())
        assertEquals(
            "what a store holds has changed. Where the writer's rows changed on purpose, give StoreSchema a new VERSION and " +
                "pin this hash under it in the writer's own commit, touching no older version's line. Where only this test's dump " +
                "changed, pin it anew in a commit that touches nothing else under search/src/main. " +
                "A change of kinds.tsv, symbols.json, kind_names.tsv, the presets' names or categories.json alone must not reach " +
                "this test: the reader takes a drawn kind's symbol from the tables of the day, a store is filed anew when its filing's " +
                "fingerprint changes, and nothing repairs the rest. Where one does reach it, the dump takes in what it must leave out. " +
                "The hash now: $hash. Each table now:\n" + tables.entries.joinToString("\n") { (t, d) -> "  $t ${sha(d).take(12)} (${d.lines().size} lines)" },
            StoreSchema.BYTES[StoreSchema.VERSION], hash,
        )
    }

    /** Two stores written alike hold alike: the hash is the rows', not a run's. */
    @Test
    fun twoStoresWrittenAlikeHoldAlike() {
        val one = store("one").use { s -> write(s); dump(s) }
        val two = store("two").use { s -> write(s); dump(s) }
        assertEquals(one, two)
        // and the dump holds what was written: the text index's words, the trees, the address points
        assertTrue(one.getValue("place_fts"), "vondelpark" in one.getValue("place_fts"))
        // (a table's first line is its columns)
        fun rows(t: String) = one.getValue(t).lines().size - 1
        assertEquals(2, rows("tree"))
        assertTrue(rows("address") >= 5)
        assertEquals(1, rows("outline"))
        assertEquals(1, rows("paths"))
        // filed under the test's own rules: the categories in the place's column, the lookup and stat rows and the tokens
        assertTrue(one.getValue("place"), one.getValue("place").lines().drop(1).any { it.split("|")[8] == "'pinned-eat'" })
        assertTrue(one.getValue("lookup"), one.getValue("lookup").lines().any { it.startsWith("${StoreSchema.CATEGORY_KEY}|'pinned-eat'|") })
        assertTrue(one.getValue("stat"), "${StoreSchema.CATEGORY_KEY}|'pinned-eat'|2" in one.getValue("stat").lines())
        assertTrue(one.getValue("place_fts"), one.getValue("place_fts").lines().any { it.startsWith("_c'pinned-eat' ") })
        // no bare positive number stands where a dictionary's string does (round 1e, B4): the place's preset,
        // category, brand and source, the lookup's and the stat's key and value, the street's city and country, and
        // a key in a tags blob
        fun cells(column: String): List<String> {
            val (t, c) = column.split(".")
            val lines = one.getValue(t).lines()
            val at = lines.first().split("|").indexOf(c)
            assertTrue("$column in ${lines.first()}", at >= 0)
            return lines.drop(1).map { it.split("|")[at] }
        }
        val bare = Regex("[1-9][0-9]*")
        for (column in VALUES + KEYS) for (v in cells(column)) assertTrue("$column: $v", !bare.matches(v))
        val bareKey = Regex("(^| )[0-9]+=(#|[0-9]+:')")
        for (column in BLOBS) for (v in cells(column)) assertTrue("$column: $v", !bareKey.containsMatchIn(v))
        assertTrue(one.getValue("place"), cells("place.tags").any { "'name'=" in it })
        // the keys of the lookup and stat rows are their strings (or a pseudo-key's number), as are the tags' keys, and
        // the kind tokens are their strings
        for (t in listOf("lookup", "stat")) assertTrue(one.getValue(t), one.getValue(t).lines().drop(1).all { it.startsWith("'") || it.startsWith("-") })
        assertTrue(one.getValue("lookup"), one.getValue("lookup").lines().any { it.startsWith("'amenity'|'cafe'|") })
        assertTrue(one.getValue("place"), one.getValue("place").lines().drop(1).any { "'name'=" in it })
        assertTrue(one.getValue("place_fts"), one.getValue("place_fts").lines().none { KIND_TOKEN.matches(it.substringBefore(' ')) })
    }

    private companion object {
        /**
         * The test's own rules: a few of the fixed places filed by category ids that `categories.json` never names, so
         * how a category is kept is pinned and a change of `categories.json` reaches no row. Their symbols are none of
         * the map's, so a place's symbol comes from its kind or its tags as it would with no category.
         */
        val OWN = Filing("StoreBytesTest: own rules") { tags ->
            when {
                tags["amenity"] in setOf("cafe", "restaurant") -> category("pinned-eat")
                tags["shop"] != null -> category("pinned-shops")
                tags["leisure"] == "park" || tags["boundary"] == "national_park" -> category("pinned-green")
                else -> null
            }
        }

        private val made = HashMap<String, Category>()

        /** A leaf of the test's own: [Category]'s constructor is the places module's, so it is called as the JVM sees it. */
        private fun category(id: String): Category = synchronized(made) {
            made.getOrPut(id) {
                val make = Category::class.java.declaredConstructors.singleOrNull { it.parameterCount == 13 }
                    ?: error("Category's constructor changed: give category() its parameters")
                make.isAccessible = true
                make.newInstance(id, false, null, "pinned", "pinned.none", 0, null, null, emptyMap<String, String>(), emptySet<String>(),
                    emptyList<String>(), emptyList<String>(), null) as Category
            }.also { c ->
                // two strings swapped in the constructor fail here, not as a changed hash that asks for a new VERSION
                check(c.id == id && c.symbol == "pinned.none" && c.family == "pinned") {
                    "Category's constructor changed: category() made ${c.id}, ${c.symbol}, ${c.family}"
                }
            }
        }

        /** The dictionary's columns, given as the strings their ids stand for. */
        val VALUES = setOf("place.preset", "place.category", "place.brand", "place.source", "lookup.v", "stat.v", "street.city", "street.country")

        /** The dictionary's key columns, given as the keys' strings (a pseudo-key as its number). */
        val KEYS = setOf("lookup.k", "stat.k")

        /** The tags blobs, given tag by tag. */
        val BLOBS = setOf("place.tags", "place.extra")

        /** A kind token of the text index: `_p`, `_c` or `_u` and a dictionary id ([Kind.token]). */
        val KIND_TOKEN = Regex("(_[a-z])([0-9]+)")
    }
}
