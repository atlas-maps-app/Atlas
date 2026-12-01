package app.atlas.search

import app.atlas.model.OsmId
import app.atlas.model.OsmType

/**
 * The tables of a region's store file. Bump [VERSION] when they change, or what goes into the text index does (its
 * words, kind tokens or importance): a store of another version is then refused when it is opened ([PlaceStore.open]
 * says so), and its region downloaded again. So do the brands its places are matched to, by which a typed brand is
 * answered (5: the app maintainer, 18 November 2026, batch 4; a store of 4 answered with the brands before it). A
 * change of the category rules is no reason: a store opened under other rules than it was filed under files its places
 * anew from their tags ([Filing], [StoreRefile]). Nor is a table that a store can do without: one opened from before it
 * has it created empty ([PlaceStore] runs [CREATE] on every opening), and an Atlas from before it does not read it (the
 * outlines, 10 November 2026).
 *
 * Coordinates are integers of 1e-7 degree ([E7]). Tags are varint blobs over two dictionaries ([TagBlob]); the lookup
 * table holds only the keys searches filter on ([TagIndex]); pure address points live in a compact table of their
 * own under deduplicated streets ([Addresses]); trees are keyed by their position's Morton code ([Morton]).
 */
internal object StoreSchema {
    const val VERSION = 5

    /**
     * What a store of each version holds, by StoreBytesTest's fixed places: the SHA-256 of every table's rows (the
     * reviewer, 18 November 2026, finding 7). A change of what the writer puts in a store changes it, and then asks for a
     * new [VERSION], pinned here beside the old ones. The rule (StoreBytesTest says the same): a change of the writer
     * brings a new [VERSION] and its hash in the writer's own commit, and touches no older version's line; a version's
     * hash that is already pinned changes only where StoreBytesTest's dump itself changed, in a commit that touches
     * nothing else under search/src/main (the app maintainer, 1 December 2026, round 1e's B2).
     *
     * Version 5's hash is of the writer's rows as round 1e lands them. The stores of version 5 that can differ are those
     * written before this landing that hold a box more than 214.7 degrees east or west of its pin, whose edge was wrong
     * before 1a68229f. No new version was made for them (the app maintainer's decision with Search, 1 December 2026):
     * schema 6 ends it, refusing those stores.
     */
    val BYTES: Map<Int, String> = mapOf(
        5 to "3d3706ada3a9284eb495252d26e2b0aea9df1f4301062e3a577a2d481e057918",
    )

    /** The tokenizer of both text indexes: Atlas folds the text itself, so it only splits; `_` starts a kind token. */
    private const val TOKENIZE = "tokenize=\"unicode61 remove_diacritics 0 tokenchars '_'\""

    val CREATE = listOf(
        "CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID",
        // The dictionaries: every tag key, and the values that repeat (kinds, operators, cities; preset, category,
        // brand and symbol ids).
        "CREATE TABLE IF NOT EXISTS tagkey(id INTEGER PRIMARY KEY, k TEXT NOT NULL UNIQUE)",
        "CREATE TABLE IF NOT EXISTS tagvalue(id INTEGER PRIMARY KEY, v TEXT NOT NULL UNIQUE)",
        // One row per place: its pin, its box as offsets from the pin (null for a point), what Atlas worked out from
        // its tags (dictionary ids), its tags blob, and what it carries besides (edit time, provider fields).
        """CREATE TABLE IF NOT EXISTS place(
            id INTEGER PRIMARY KEY,
            lat INTEGER NOT NULL, lon INTEGER NOT NULL,
            ds INTEGER, dw INTEGER, dn INTEGER, de INTEGER,
            preset INTEGER, category INTEGER, brand INTEGER, symbol INTEGER NOT NULL,
            tags BLOB NOT NULL, extra BLOB, edited INTEGER, source INTEGER)""",
        "CREATE VIRTUAL TABLE IF NOT EXISTS place_rt USING rtree_i32(id, west, east, south, north)",
        // The kinds and facets searches filter on, as dictionary ids; category and brand under negative keys.
        "CREATE TABLE IF NOT EXISTS lookup(k INTEGER NOT NULL, v INTEGER NOT NULL, place INTEGER NOT NULL, PRIMARY KEY(k, v, place)) WITHOUT ROWID",
        // Counts: places per (key, value) of the lookup table and per preset; places per key (v = -1) for every key.
        "CREATE TABLE IF NOT EXISTS stat(k INTEGER NOT NULL, v INTEGER NOT NULL, n INTEGER NOT NULL, PRIMARY KEY(k, v)) WITHOUT ROWID",
        // Names in every language, operators and refs, the kind tokens, the address: folded, one column, rowids only.
        """CREATE VIRTUAL TABLE IF NOT EXISTS place_fts USING fts5(text, content='', columnsize=0, detail=none, prefix='2', $TOKENIZE)""",
        // Streets of the address points: a name (or `addr:place`) with its postcode, town and grid cell.
        """CREATE TABLE IF NOT EXISTS street(
            id INTEGER PRIMARY KEY, name TEXT NOT NULL, kind INTEGER NOT NULL, postcode TEXT, city INTEGER, country INTEGER,
            cell INTEGER NOT NULL, n INTEGER NOT NULL DEFAULT 0)""",
        "CREATE VIRTUAL TABLE IF NOT EXISTS street_rt USING rtree_i32(id, west, east, south, north)",
        """CREATE VIRTUAL TABLE IF NOT EXISTS street_fts USING fts5(text, content='', columnsize=0, detail=none, $TOKENIZE)""",
        // An address point: its street, its number, its position as offsets from its street's cell corner, and its
        // element's packed OSM id (its key: points stacked at one position are told apart, and keep their key across
        // imports).
        "CREATE TABLE IF NOT EXISTS address(street INTEGER NOT NULL, hn TEXT NOT NULL, lat INTEGER NOT NULL, lon INTEGER NOT NULL, osm INTEGER, PRIMARY KEY(street, hn)) WITHOUT ROWID",
        // The typo vocabulary: distinct words ordered by length, and per trigram the words that have it.
        "CREATE TABLE IF NOT EXISTS word(id INTEGER PRIMARY KEY, w TEXT NOT NULL, n INTEGER NOT NULL)",
        "CREATE TABLE IF NOT EXISTS gram(g INTEGER PRIMARY KEY, words BLOB NOT NULL)",
        // Trees for the map engine: keyed by the Morton code of their position, with a tiny kind id.
        "CREATE TABLE IF NOT EXISTS treekind(id INTEGER PRIMARY KEY, leaf_type TEXT, genus TEXT)",
        "CREATE TABLE IF NOT EXISTS tree(id INTEGER PRIMARY KEY, kind INTEGER NOT NULL, height INTEGER)",
        // The outlines of the areas a park's page draws (parks, reserves, national parks) under their places' keys,
        // simplified and packed ([Outlines]); the packer writes them, from the extract's whole geometry.
        "CREATE TABLE IF NOT EXISTS outline(id INTEGER PRIMARY KEY, rings BLOB NOT NULL)",
        // The paths in those its plan draws them for (up to 3 km across), under the same keys: a row with no lines says the
        // area has none, no row that the store does not keep them.
        "CREATE TABLE IF NOT EXISTS paths(id INTEGER PRIMARY KEY, lines BLOB NOT NULL)",
    )

    /** Every table of this version, for [PlaceStore.clear]. */
    val TABLES = listOf(
        "place", "place_rt", "lookup", "stat", "place_fts", "street", "street_rt", "street_fts", "address", "word", "gram",
        "treekind", "tree", "outline", "paths", "tagkey", "tagvalue",
    )

    /** Longest tag value held by its id in the lookup table; longer ones are held as present and checked on the row. */
    const val MAX_INDEXED_VALUE = 40

    /** Pseudo-keys of the lookup and statistics tables, below every tag key id. */
    const val CATEGORY_KEY = -1
    const val BRAND_KEY = -2
    const val PRESET_KEY = -3

    /** The value of a statistics row that counts a key's places, whatever their values. */
    const val ANY_VALUE = -1

    /** Store keys fit in 40 bits: OSM ids below 2^38 (about 2.7e11; today's node ids are near 1.3e10). */
    const val KEY_BITS = 40
    const val KEY_MASK = (1L shl KEY_BITS) - 1
    const val MAX_OSM_ID = (1L shl (KEY_BITS - 2)) - 1

    // An OSM id packs into one integer: id × 4 + type (0 node, 1 way, 2 relation); 3 marks a place from elsewhere.
    fun pack(id: OsmId): Long {
        require(id.id in 0..MAX_OSM_ID) { "OSM id ${id.id} is beyond what the store keys hold" }
        return (id.id shl 2) or id.type.ordinal.toLong()
    }

    fun unpack(key: Long): OsmId? {
        val t = (key and 3L).toInt()
        if (t == 3) return null
        return OsmId(OsmType.entries[t], key ushr 2)
    }

    /** The key of a place without an OSM id: a stable 38-bit hash of its source and position, tagged as foreign. */
    fun foreignKey(sourceKey: String): Long {
        var h = -0x340d631b7bdddcdbL
        for (c in sourceKey) {
            h = h xor c.code.toLong()
            h *= 0x100000001b3L
        }
        return ((h ushr (64 - (KEY_BITS - 2))) shl 2) or 3L
    }

    /**
     * The text index's rowid of a place: its importance (0 to 255) inverted in the high bits, its key below, so the
     * index hands out the most important matches first and the key is the rowid's low bits.
     */
    fun textRow(key: Long, importance: Int): Long = ((255 - importance.coerceIn(0, 255)).toLong() shl KEY_BITS) or (key and KEY_MASK)

    fun keyOfTextRow(row: Long): Long = row and KEY_MASK
}
