package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmType
import app.atlas.providers.OverpassElement
import androidx.sqlite.SQLiteStatement
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.security.MessageDigest

/**
 * What a store holds, held by a hash (the reviewer, 18 November, finding 7): fixed places in, every table's rows out in
 * a fixed order, the text indexes by their words and the rows that hold each, and their SHA-256 pinned beside
 * [StoreSchema.VERSION] in [StoreSchema.BYTES]. A change of what the writer puts in a store (the lookup keys, the fold,
 * the importance, the kind tokens, the brands) changes the hash, and asks for a new VERSION: the old stores are then
 * refused and taken again, where today they would answer by the old rules and nothing would say so.
 *
 * The rows, not the file: SQLite's pages and FTS5's segments may differ between two SQLite builds with the same rows.
 */
class StoreBytesTest {
    private fun node(id: Long, lat: Double, lon: Double, vararg tags: Pair<String, String>) =
        OverpassElement(OsmType.NODE, id, mapOf(*tags), lat, lon)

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
        // an area with its box (a park), a church with its tower's height
        w.add(OverpassElement(OsmType.WAY, 10, mapOf("leisure" to "park", "name" to "Vondelpark", "wheelchair" to "yes"),
            center = LatLon(52.3580, 4.8686), bounds = BBox(4.8580, 52.3550, 4.8820, 52.3620)))
        w.add(OverpassElement(OsmType.WAY, 11, mapOf("amenity" to "place_of_worship", "religion" to "christian", "building" to "church",
            "name" to "Westerkerk", "height" to "85"), center = LatLon(52.3745, 4.8838), bounds = BBox(4.8832, 52.3742, 4.8845, 52.3749)))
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
                // the import's time is no part of what a store says
                val where = if (t == "meta") " WHERE key <> 'imported'" else ""
                val n = s.stmt("SELECT * FROM $t LIMIT 0") { st -> st.getColumnCount() }
                s.stmt("SELECT * FROM $t$where ORDER BY ${(1..n).joinToString(",")}") { st -> buildList { while (st.step()) add(row(st)) } }
                    .joinToString("\n")
            }
        }
        out
    }

    private fun sha(text: String) = MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }

    @Test
    fun aStoresRowsAreTheOnesItsVersionWasPinnedWith() {
        val tables = PlaceStore.inMemory().use { s -> write(s); dump(s) }
        val hash = sha(tables.entries.joinToString("\n\n") { (t, d) -> "$t\n$d" })
        assertEquals("the newest pinned version is this Atlas's", StoreSchema.VERSION, StoreSchema.BYTES.keys.max())
        assertEquals(
            "what a store holds has changed: give StoreSchema a new VERSION and pin this hash under it (never change an old " +
                "one). Each table now:\n" + tables.entries.joinToString("\n") { (t, d) -> "  $t ${sha(d).take(12)} (${d.lines().size} lines)" },
            StoreSchema.BYTES[StoreSchema.VERSION], hash,
        )
    }

    /** Two stores written alike hold alike: the hash is the rows', not a run's. */
    @Test
    fun twoStoresWrittenAlikeHoldAlike() {
        val one = PlaceStore.inMemory().use { s -> write(s); dump(s) }
        val two = PlaceStore.inMemory().use { s -> write(s); dump(s) }
        assertEquals(one, two)
        // and the dump holds what was written: the text index's words, the trees, the address points
        assertTrue(one.getValue("place_fts"), "vondelpark" in one.getValue("place_fts"))
        assertEquals(2, one.getValue("tree").lines().size)
        assertTrue(one.getValue("address").lines().size >= 5)
    }
}
