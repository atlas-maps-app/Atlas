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
 * longest value held by its id, the fold, the importance, the kind tokens, the brands, the boxes, the outlines' and
 * paths' encoding) changes the hash, and asks for a new VERSION: the old stores are then refused and taken again, where
 * today they would answer by the old rules and nothing would say so.
 *
 * Not what a filing anew rewrites, which is no reason for a version ([StoreSchema]'s KDoc): the places are filed under
 * rules of the test's own ([OWN]), by category ids that `categories.json` never names (the app maintainer, 30
 * November, round 1e's point 1). So the category column, its lookup and stat rows under [StoreSchema.CATEGORY_KEY] and
 * its `_c` tokens are pinned, by rules that never change, and `categories.json` reaches none of them. A place's symbol
 * (kinds, symbols), which the reader takes from the tables of the day, is left out with the dictionary's strings that
 * are only symbols.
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

    /** Every column of [st]'s row, typed, as text. */
    private fun row(st: SQLiteStatement): String = (0 until st.getColumnCount()).joinToString("|") { i ->
        if (st.isNull(i)) "null" else when (st.getColumnType(i)) {
            androidx.sqlite.SQLITE_DATA_BLOB -> "x" + st.getBlob(i).joinToString("") { "%02x".format(it) }
            androidx.sqlite.SQLITE_DATA_INTEGER -> st.getLong(i).toString()
            androidx.sqlite.SQLITE_DATA_FLOAT -> st.getDouble(i).toString()
            else -> "'" + st.getText(i) + "'"
        }
    }

    /** Each table's dump, by name: its rows in order; a text index's words, each with the rows that hold it. */
    private fun dump(s: PlaceStore): Map<String, String> = s.locked {
        val out = sortedMapOf<String, String>()
        for (t in StoreSchema.TABLES + "meta") {
            out[t] = if (t.endsWith("_fts")) {
                s.exec("CREATE VIRTUAL TABLE IF NOT EXISTS temp.v_$t USING fts5vocab(main, $t, 'row')")
                val words = s.stmt("SELECT term FROM temp.v_$t ORDER BY term") { st -> buildList { while (st.step()) add(st.getText(0)) } }
                words.joinToString("\n") { w ->
                    val rows = s.stmt("SELECT rowid FROM $t WHERE $t MATCH ?1 ORDER BY rowid") { st ->
                        st.bindText(1, "\"" + w.replace("\"", "\"\"") + "\"")
                        buildList { while (st.step()) add(st.getLong(0)) }
                    }
                    "$w ${rows.joinToString(",")}"
                }
            } else {
                // the import's time is no part of what a store says; a place's symbol is the tables' of the day (above)
                val where = if (t == "meta") " WHERE key <> 'imported'" else ""
                val cols = s.stmt("SELECT * FROM $t LIMIT 0") { st -> (0 until st.getColumnCount()).map { st.getColumnName(it) } }
                val select = cols.map { c ->
                    when {
                        t == "place" && c == "symbol" -> "NULL"
                        t == "tagvalue" && c == "v" -> "CASE WHEN id IN (SELECT symbol FROM place) THEN '(a symbol)' ELSE v END"
                        else -> c
                    }
                }
                s.stmt("SELECT ${select.joinToString(",")} FROM $t$where ORDER BY ${(1..cols.size).joinToString(",")}") { st -> buildList { while (st.step()) add(row(st)) } }
                    .joinToString("\n")
            }
        }
        out
    }

    private fun sha(text: String) = MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }

    @Test
    fun aStoresRowsAreTheOnesItsVersionWasPinnedWith() {
        val tables = store("pinned").use { s -> write(s); dump(s) }
        val hash = sha(tables.entries.joinToString("\n\n") { (t, d) -> "$t\n$d" })
        assertEquals("the newest pinned version is this Atlas's", StoreSchema.VERSION, StoreSchema.BYTES.keys.max())
        assertEquals(
            "what a store holds has changed. Where the writer's rows changed on purpose, give StoreSchema a new VERSION and " +
                "pin this hash under it (never change an old one). A change of categories.json, kinds or symbols alone must " +
                "not reach this test (a filing anew repairs it): where it does, the dump takes in what it must leave out. " +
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
        assertEquals(2, one.getValue("tree").lines().size)
        assertTrue(one.getValue("address").lines().size >= 5)
        assertEquals(1, one.getValue("outline").lines().size)
        assertEquals(1, one.getValue("paths").lines().size)
        // filed under the test's own rules: a category in the place's column, the lookup and stat rows and the tokens
        assertTrue(one.getValue("place"), one.getValue("place").lines().any { it.split("|")[8] != "null" })
        assertTrue(one.getValue("lookup"), one.getValue("lookup").lines().any { it.startsWith("${StoreSchema.CATEGORY_KEY}|") })
        assertTrue(one.getValue("stat"), one.getValue("stat").lines().any { it.startsWith("${StoreSchema.CATEGORY_KEY}|") })
        assertTrue(one.getValue("place_fts"), one.getValue("place_fts").lines().any { it.startsWith("_c") })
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
                val make = Category::class.java.declaredConstructors.single { it.parameterCount == 13 }
                make.isAccessible = true
                make.newInstance(id, false, null, "pinned", "pinned.none", 0, null, null, emptyMap<String, String>(), emptySet<String>(),
                    emptyList<String>(), emptyList<String>(), null) as Category
            }
        }
    }
}
