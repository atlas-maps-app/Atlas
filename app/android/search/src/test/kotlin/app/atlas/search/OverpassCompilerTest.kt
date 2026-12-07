package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.providers.OverpassArea
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Golden tests: the QL behind the `{} QL` button, character for character. */
class OverpassCompilerTest {
    private val box = OverpassArea.Box(BBox(4.87, 52.37, 4.89, 52.38))
    private val me = LatLon(52.3745, 4.8838)

    private fun ql(text: String) = OverpassCompiler.compile(QueryParser.parse(text).query, box, me)

    @Test
    fun plainFilters() {
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"]["outdoor_seating"="yes"](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=cafe and outdoor_seating=yes"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["cuisine"~"pizza",i](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("cuisine~pizza"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            node["amenity"="bench"](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("type:node amenity=bench"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"](newer:"2026-01-01T00:00:00Z")(52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=cafe newer:2026-01-01"),
        )
    }

    @Test
    fun unitsOpeningHoursAndAreas() {
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["socket:type2_combo:output"](if: !is_number(t["socket:type2_combo:output"]) || number(t["socket:type2_combo:output"]) >= 150)(52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("\"socket:type2_combo:output\">=150kW"),
        )
        // toilets are open whenever their hours are not mapped: the client checks the hours, the server sends all
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="toilets"]["wheelchair"="yes"](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=toilets wheelchair=yes open now"),
        )
        // a café is not: only those with hours can be open
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"]["opening_hours"](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=cafe open now"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            area["name"="Amsterdam"]["boundary"="administrative"]->.area1;
            nwr["amenity"="cafe"](area.area1)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=cafe in Amsterdam"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"](around:500,52.3745,4.8838)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("cafe within 500 m"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="fuel"](around:500,52.37,4.88,52.38,4.9)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.and(Query.tags("amenity=fuel"), Query.AlongRoute(listOf(LatLon(52.37, 4.88), LatLon(52.38, 4.90)), 500.0)), null),
        )
    }

    @Test
    fun aNearBAndChains() {
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="bicycle_rental"](52.3682014,4.8670533,52.3817986,4.8929467)->.near1;
            nwr["shop"="bicycle"](around.near1:200)(52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            .near1 out tags bb qt;
            """.trimIndent(),
            ql("shop=bicycle near amenity=bicycle_rental 200m"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="bicycle_rental"](52.3682014,4.8670533,52.3817986,4.8929467)->.near1;
            nwr["leisure"="park"](52.3682014,4.8670533,52.3817986,4.8929467)->.near2;
            nwr["amenity"="cafe"](around.near1:200)(around.near2:200)(52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            .near1 out tags bb qt;
            .near2 out tags bb qt;
            """.trimIndent(),
            // wifi is wanted: cafés that do not say come too, so the server is not asked for it
            ql("wifi café near a bike dock & a park"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"](52.37,4.87,52.38,4.89)->.s1;
            nwr["amenity"~"^(bar|pub|biergarten)${'$'}",i](52.3682014,4.8670533,52.3817986,4.8929467)->.near1;
            nwr.s1(around.near1:200)->.s2;
            (.s1; - .s2;)->.result;
            .result out tags bb qt;
            .near1 out tags bb qt;
            """.trimIndent(),
            ql("café not near a bar"),
        )
    }

    @Test
    fun brandsUnionsAndNegations() {
        assertEquals(
            """
            [out:json][timeout:60];
            (
              nwr["brand:wikidata"="Q1653985"](52.37,4.87,52.38,4.89);
              nwr["brand"="Albert Heijn"](52.37,4.87,52.38,4.89);
            )->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("albert heijn"),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            (
              nwr["amenity"="bar"]["cuisine"!="pizza"](52.37,4.87,52.38,4.89);
              nwr["amenity"="pub"]["cuisine"!="pizza"](52.37,4.87,52.38,4.89);
            )->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("(amenity=bar or amenity=pub) and not cuisine=pizza"),
        )
        // a cuisine list matches by its parts, as offline
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="restaurant"]["cuisine"~"(^|;)\\s*pizza\\s*(;|${'$'})"](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("amenity=restaurant and cuisine=pizza"),
        )
        // what filters cannot say becomes a set difference
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"="cafe"](52.37,4.87,52.38,4.89)->.s1;
            nwr["amenity"="bar"](52.3695503,4.8692634,52.3804497,4.8907366)->.near1;
            nwr(around.near1:50)(52.37,4.87,52.38,4.89)->.s2;
            (.s1; - .s2;)->.result;
            .result out tags bb qt;
            .near1 out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.and(Query.tags("amenity=cafe"), Query.Not(Query.Near(Query.All, Query.tags("amenity=bar"), 50.0))), box),
        )
    }

    /**
     * Online folds what offline folds (Search's N1): every letter of the three alphabets that [Text.fold] folds to one
     * ASCII letter stands in that letter's row, both cases, on a matcher that folds ASCII's two cases alone, and the
     * letter typed as itself finds the plain one. "dakovo" finds "Đakovo"; "Đakovo" typed finds "Dakovo".
     */
    @Test
    fun onlineFoldsEveryLetterThatOfflineFolds() {
        val filter = Regex("""\[~"\^\(name[^"]*"~"((?:[^"\\]|\\.)*)",i\]""")
        fun finds(typed: String, name: String): Boolean {
            val ql = OverpassCompiler.compile(Query.Name(typed), box)
            val regexes = filter.findAll(ql).map { it.groupValues[1].replace("\\\\", "\\") }.toList()
            assertTrue("a name filter in $ql", regexes.isNotEmpty())
            return regexes.all { java.util.regex.Pattern.compile(it, java.util.regex.Pattern.CASE_INSENSITIVE).matcher(name).find() }
        }
        val missed = ArrayList<String>()
        var letters = 0
        for (range in listOf(0x00C0..0x024F, 0x0370..0x03FF, 0x0400..0x04FF, 0x1E00..0x1EFF)) for (cp in range) {
            val c = cp.toChar()
            if (!c.isLetter()) continue
            val plain = app.atlas.places.Text.fold(c.toString()).singleOrNull()?.takeIf { it in 'a'..'z' } ?: continue
            letters++
            // a word of two letters narrows; one of one is left out
            if (!finds("$plain$plain", "x$c$c")) missed += "$c (U+%04X) in $plain's row".format(cp)
            if (!finds("$c$c", "x$plain$plain")) missed += "$c (U+%04X) typed, $plain".format(cp)
        }
        assertTrue("the ranges hold the letters ($letters)", letters > 500)
        assertTrue("missed: $missed", missed.isEmpty())
        assertTrue("dakovo", finds("dakovo", "Đakovo"))
        assertTrue("Đakovo typed", finds("Đakovo", "Dakovo"))
        // a letter that folds to two keeps the row of its own cases
        assertTrue("ǆ", finds("ǆungla", "Ǆungla"))
    }

    /**
     * A name online folds accents and takes its words in any order, as the offline match does (the reviewer, 18
     * November, finding 3): every name filter in the QL finds the place's name, on a matcher that folds ASCII's two cases
     * alone, as the server the rows are written for does (the search maintainer, 19 November, round 1c's point 3).
     */
    @Test
    fun aNameOnlineFoldsAccentsAndTakesItsWordsInAnyOrder() {
        val filter = Regex("""\[~"\^\(name[^"]*"~"((?:[^"\\]|\\.)*)",i\]""")
        fun finds(typed: String, name: String): Boolean {
            val ql = OverpassCompiler.compile(Query.Name(typed), box)
            val regexes = filter.findAll(ql).map { it.groupValues[1].replace("\\\\", "\\") }.toList()
            assertTrue("a name filter in $ql", regexes.isNotEmpty())
            // CASE_INSENSITIVE without UNICODE_CASE: Kotlin's IGNORE_CASE adds it and would forgive what the rows are for
            return regexes.all { java.util.regex.Pattern.compile(it, java.util.regex.Pattern.CASE_INSENSITIVE).matcher(name).find() }
        }
        assertTrue("cafe de jaren", finds("cafe de jaren", "Café de Jaren"))
        assertTrue("jaren cafe", finds("jaren cafe", "Café de Jaren"))
        assertTrue("Muller", finds("Muller", "Müller"))
        assertTrue("MULLER", finds("MULLER", "MÜLLER"))
        assertTrue("strasse", finds("hauptstrasse", "Hauptstraße"))
        assertTrue("typed with its accent", finds("Café Molen", "Cafe de Molen"))
        // a name typed as it is spelled is found as before, in any script the folding takes marks from
        for ((typed, name) in listOf(
            "Kőbánya" to "Kőbánya", "kobanya" to "Kőbánya", "Αθήνα" to "Αθήνα", "αθηνα" to "Αθήνα", "Йошкар" to "Йошкар-Ола",
            "Ștefan cel Mare" to "Ștefan cel Mare", "stefan" to "Ștefan cel Mare", "Kadıköy" to "Kadıköy", "kadikoy" to "Kadıköy",
            "Hà Nội" to "Hà Nội", "Москва" to "Москва", "東京" to "東京駅",
        )) assertTrue("$typed in $name", finds(typed, name))
        // and in every script the folding would take apart: Hangul syllables, voiced kana, Thai and Indic vowel signs and
        // tone marks, the hamza (the search maintainer, 19 November)
        for ((typed, name) in listOf(
            "서울역" to "서울역", "スターバックス" to "スターバックス コーヒー", "ร้านกาแฟ" to "ร้านกาแฟ", "दिल्ली" to "नई दिल्ली",
            "أبو ظبي" to "أبو ظبي", "תל אביב" to "תל אביב",
            // two letters that are also a ligature keep their own accents
            "citroen" to "Citroën", "cafe noel" to "Café Noël", "michael" to "Michaël", "Citroën" to "Citroën", "oeuvre" to "Œuvre",
            "aeroport" to "Æroport", "strasse" to "Strasse",
            // and the accent typed is kept ("Aéroport" finds "Aéroport Paris-Orly")
            "Aéroport" to "Aéroport Paris-Orly", "aeroport" to "Aéroport Paris-Orly", "Noël" to "Café Noël", "Chloé" to "Chloé",
            "chloe" to "Chloé", "Michaël" to "Michaël", "Ploërmel" to "Ploërmel", "ploermel" to "Ploërmel", "Sáenz" to "Sáenz",
            "saenz" to "Sáenz", "ガスト" to "ガスト", "أحمد" to "أحمد",
        )) assertTrue("$typed in $name", finds(typed, name))
        // a digit is a word: "Bar 1" is not every bar
        assertFalse("Bar 1 in Bar 2", finds("Bar 1", "Bar 2"))
        assertTrue("Bar 1", finds("Bar 1", "Bar 1"))
        // what has no row goes exactly as typed: not lower-cased (a script with capitals and no row, a letter outside the
        // three alphabets' ranges, a full-width letter, a numeral), not recomposed (the one-code-point ज़, a compatibility
        // ideograph); words all of one letter as their rows one after the other; a single letter of another script narrows
        for ((typed, name) in listOf(
            "Երևան" to "Երևան", "Հայաստան" to "Հայաստան", "Ἀθῆναι" to "Ἀθῆναι", "Ԝарқан" to "Ԝарқан", "Ɔdɔ" to "Ɔdɔ", "Ɛwe" to "Ɛwe",
            "ＦＵＬＬ" to "ＦＵＬＬ", "Ⅷ" to "Ⅷ", "\u092C\u093E\u095B\u093E\u0930" to "\u092C\u093E\u095B\u093E\u0930", "\uFA10" to "\uFA10",
            "c a" to "C&A", "h m" to "H&M", "東京 駅" to "東京駅",
        )) assertTrue("$typed in $name", finds(typed, name))
        assertFalse("東京 駅 in 東京タワー", finds("東京 駅", "東京タワー"))
        // a numeral is a word, as a digit is: "Bar Ⅷ" is not every bar
        assertFalse("Bar Ⅷ in Bar Ⅸ", finds("Bar Ⅷ", "Bar Ⅸ"))
        // and the filters' size has a bound: a 40-letter name within 8,300 bytes
        for (forty in listOf("Kőbánya Ștefan Hauptstraße Citroën Αθήνα Noël", "aeiouyaeiouyaeiouyaeiouyaeiouyaeiouyaeio", "a".repeat(40))) {
            val bytes = OverpassCompiler.nameWords(forty).sumOf { it.toByteArray().size }
            assertTrue("40 letters ($forty): $bytes bytes", bytes <= 8_300)
        }
        assertFalse("another café", finds("cafe de jaren", "Café Hoppe"))
        assertFalse("a word missing", finds("albert heijn", "Albert Cuyp"))
    }

    /**
     * "Taller than the Dom" online: the Dom's places are in the answer, so the client finds its height there wherever
     * the Dom is, near the area or not (the reviewer, 18 November, finding 9). The comparison itself still narrows
     * nothing on the server.
     */
    @Test
    fun aComparisonWithANamedPlaceFetchesThatPlace() {
        val q = Query.and(Query.tags("man_made=tower"), Query.Than("height", app.atlas.places.CompareOp.GT, Query.Name("Dom")))
        val ql = OverpassCompiler.compile(q, box)
        val sets = Regex("""->\.(\w+);""").findAll(ql).map { it.groupValues[1] }.toList()
        // asked among the places that say a height (Search's S5): a union of a statement a key, into one set
        val dom = Regex("""\((?:\n\s*nwr\[[^\n]*~"\^\(name[^\n]*;)+\n\)->\.(\w+);""").find(ql)?.groupValues?.get(1)
        assertTrue("a set of the places called Dom:\n$ql", dom != null && dom in sets)
        assertTrue("and they are in the answer:\n$ql", ".$dom out tags bb qt;" in ql)
        // looked for beyond the area searched: a box grown around it
        assertFalse("the Dom asked only inside the area:\n$ql", Regex("""~"[^"]*",i\]\(52\.37,4\.87,52\.38,4\.89\)""").containsMatchIn(ql))
        assertTrue("the towers themselves are still the result:\n$ql", "man_made\"=\"tower\"](52.37,4.87,52.38,4.89)" in ql)
    }

    /**
     * Every key whose values are `;` lists finds a value among its parts online, as the offline filter does: one list,
     * TagFilter's, for both (the reviewer, 18 November, finding 9: "shop=clothes and clothes=women" lost every "women;men").
     */
    @Test
    fun everyListKeysPartIsFoundOnline() {
        val keys = listOf(
            "cuisine", "sport", "vending", "beauty", "clothes", "shoes", "healthcare:speciality", "produce", "crop", "trade",
            "social_facility:for", "school", "massage", "repair", "service:bicycle", "craft", "diet", "religion", "service:vehicle",
        )
        val missed = keys.filter { k ->
            val ql = OverpassCompiler.compile(Query.tags("$k=women"), box)
            val filter = Regex("""\["${Regex.escape(k)}"(=|~)"((?:[^"\\]|\\.)*)"""").find(ql) ?: return@filter true
            val (op, value) = filter.destructured
            val v = value.replace("\\\\", "\\")
            !(op == "~" && Regex(v).containsMatchIn("men;women") && Regex(v).containsMatchIn("women") && !Regex(v).containsMatchIn("womenswear"))
        }
        assertEquals(emptyList<String>(), missed)
    }

    @Test
    fun namesCategoriesAndLimits() {
        // a filter a word, each letter with its accents ([aNameOnlineFoldsAccentsAndTakesItsWordsInAnyOrder])
        val words = OverpassCompiler.nameWords("Café Molen")
        assertEquals(2, words.size)
        assertEquals(
            """
            [out:json][timeout:60];
            nwr${words.joinToString("") { "[~\"^(name|name:[a-z_-]+|alt_name|old_name|official_name|short_name|loc_name|brand)${'$'}\"~\"$it\",i]" }}(52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.Name("Café Molen"), box),
        )
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["amenity"~"^(bar|pub|biergarten|nightclub)${'$'}",i](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.Category("drinks"), box),
        )
        // a category of two rules asks for both
        assertEquals(
            """
            [out:json][timeout:60];
            (
              nwr["tourism"="viewpoint"](52.37,4.87,52.38,4.89);
              nwr["leisure"="bird_hide"](52.37,4.87,52.38,4.89);
            )->.result;
            .result out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.Category("viewpoint"), box),
        )
        // a count is the client's, with or without a check of its own to make: never sent ([aCountIsNeverSentToTheServer])
        assertTrue(OverpassCompiler.compile(Query.Limit(Query.tags("amenity=cafe"), 10), box).contains(".result out tags bb qt;"))
        assertTrue(OverpassCompiler.compile(Query.Limit(Query.and(Query.tags("amenity=cafe"), Query.OpenAt(OpenTime.Now)), 10), box).contains(".result out tags bb qt;"))
        assertEquals(
            """
            [out:json][timeout:60];
            node(id:26973327)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            OverpassCompiler.compile(Query.Id(app.atlas.model.OsmId.parse("n26973327")!!), null),
        )
    }

    @Test
    fun manyAlternativesBecomeSetsInsteadOfRecursingForever() {
        // 6 × 6 alternatives are more than one statement each should spell: each disjunction becomes a set
        val big = OverpassCompiler.compile(Query.tags("(a=1 or a=2 or a=3 or a=4 or a=5 or a=6) and (b=1 or b=2 or b=3 or b=4 or b=5 or b=6) and c=x"), box)
        assertTrue(big, big.contains("->.s1;") && big.contains("->.s2;"))
        assertTrue(big, big.contains("nwr.s1.s2[\"c\"=\"x\"]->.result;"))
        for (v in 1..6) assertTrue(big, big.contains("[\"a\"=\"$v\"]") && big.contains("[\"b\"=\"$v\"]"))
        // what the fuzzing found: goods (a union of shops) with another goods word and a property
        val goods = OverpassCompiler.compile(QueryParser.parse("wifi batteries hooks wheelchair=yes").query, box)
        assertTrue(goods, goods.contains("[\"shop\"=\"electronics\"]") && goods.contains("[\"shop\"=\"variety_store\"]"))
        // filters that multiply too far next to a part that needs set algebra are kept, not dropped
        val q = Query.and(
            Query.tags("a=1 or a=2 or a=3 or a=4 or a=5 or a=6"), Query.tags("b=1 or b=2 or b=3 or b=4 or b=5 or b=6"),
            Query.NotNear(Query.tags("amenity=cafe"), Query.tags("amenity=bar"), 50.0),
        )
        val kept = OverpassCompiler.compile(q, box)
        for (v in 1..6) assertTrue(kept, kept.contains("[\"a\"=\"$v\"]") && kept.contains("[\"b\"=\"$v\"]"))
        assertTrue(kept, kept.contains("[\"amenity\"=\"cafe\"]"))
    }

    @Test
    fun aNearSetAskedTwiceIsFetchedOnce() {
        val q = Query.and(
            Query.Near(Query.tags("amenity=cafe"), Query.tags("amenity=bicycle_rental"), 200.0),
            Query.NotNear(Query.All, Query.tags("amenity=bar"), 50.0),
        )
        val ql = OverpassCompiler.compile(q, box)
        assertEquals(ql, 1, Regex("""\["amenity"="bicycle_rental"]""").findAll(ql).count())
        assertEquals(ql, 1, Regex("""\["amenity"="bar"]""").findAll(ql).count())
        assertEquals(ql, 2, Regex("""out tags bb qt;""").findAll(ql).count() - 1)
        assertTrue(ql, !ql.contains("near3"))
    }

    @Test
    fun anchoredWordsOnAListKeyMatchOnePart() {
        // offline, "italian;pizza" passes cuisine~^(pizza|pasta)$; online it must too
        assertEquals(
            """
            [out:json][timeout:60];
            nwr["cuisine"~"(^|;)\\s*(pizza|pasta)\\s*(;|${'$'})",i](52.37,4.87,52.38,4.89)->.result;
            .result out tags bb qt;
            """.trimIndent(),
            ql("cuisine~^(pizza|pasta)$"),
        )
        assertTrue(app.atlas.places.TagFilter.parse("cuisine~^(pizza|pasta)$").matches(mapOf("cuisine" to "italian;pizza")))
    }

    /**
     * A count is the client's to keep: Overpass cuts `out … qt N` in quadtile order, so a count sent leaves the server's
     * first three for the client to sort, not the nearest three (the reviewer, 18 November 2026).
     */
    @Test
    fun aCountIsNeverSentToTheServer() {
        val cut = Regex("""out tags bb qt \d+;""")
        val asked = listOf(
            Query.Limit(Query.Sort(Query.tags("amenity=pharmacy"), SortBy.DISTANCE), 3),
            Query.Limit(Query.tags("amenity=pharmacy"), 3),
            QueryParser.parse("3 nearest pharmacies").query,
            QueryParser.parse("5 tallest buildings").query,
        )
        for (q in asked) {
            val ql = OverpassCompiler.compile(q, box, me)
            assertTrue("$q:\n$ql", !cut.containsMatchIn(ql) && ql.endsWith(".result out tags bb qt;"))
        }
    }

    @Test
    fun aQueryThatSelectsEverythingNeedsAnArea() {
        for (q in listOf(Query.Not(Query.Near(Query.All, Query.tags("amenity=bar"), 50.0)), Query.OpenAt(OpenTime.Now), Query.Type(app.atlas.model.OsmType.NODE))) {
            val e = runCatching { OverpassCompiler.compile(q, null) }.exceptionOrNull()
            assertTrue("$q: $e", e is IllegalArgumentException)
        }
        // with an area it is fine
        assertTrue(OverpassCompiler.compile(Query.OpenAt(OpenTime.Now), box).contains("nwr(52.37,4.87,52.38,4.89)->.result;"))
    }

    /** The name filters of [typed] online, matched as a server folding ASCII's cases alone matches them. */
    private fun findsOnline(typed: String, name: String): Boolean {
        val filter = Regex("""\[~"\^\(name[^"]*"~"((?:[^"\\]|\\.)*)",i\]""")
        val ql = OverpassCompiler.compile(Query.Name(typed), box)
        val regexes = filter.findAll(ql).map { it.groupValues[1].replace("\\\\", "\\") }.toList()
        assertTrue("a name filter in $ql", regexes.isNotEmpty())
        return regexes.all { java.util.regex.Pattern.compile(it, java.util.regex.Pattern.CASE_INSENSITIVE).matcher(name).find() }
    }

    /**
     * A sign typed between letters narrows (Search's S4): a piece of one letter that touches its neighbour through signs
     * alone stays with it, the signs as typed, so "C&A" is not every name with a c and later an a, nor "Q-Park" every park.
     */
    @Test
    fun aSignTypedBetweenLettersNarrows() {
        for ((typed, name, not) in listOf(
            Triple("C&A", "C&A", "Cafe Amsterdam"), Triple("H&M", "H&M", "Hotel Mercure"), Triple("P+R", "P+R Zeeburg", "Praxis"),
            Triple("Q-Park", "Q-Park Europarking", "Vondelpark"), Triple("E.ON", "E.ON", "London"), Triple("t-mobile", "T-Mobile", "Mobile Repair"),
            Triple("H&M Kids", "H&M Kids", "Kids Paradise"),
        )) {
            assertTrue("$typed finds $name", findsOnline(typed, name))
            assertFalse("$typed finds $not", findsOnline(typed, not))
        }
        // typed with a space the letters go one after the other, as before; an apostrophe joins nothing
        for ((typed, name) in listOf("c a" to "C&A", "h m" to "H&M", "Café 't Smalle" to "Café 't Smalle", "'t Zusje" to "'t Zusje",
            "café de l'opéra" to "Café de l\u2019Opéra")) assertTrue("$typed finds $name", findsOnline(typed, name))
    }

    /**
     * A comparison's other place is asked among the places that say the measure (Search's S5): no name statement over
     * the box grown by 50 km without one of the measure's keys, and the box is that one.
     */
    @Test
    fun aComparisonsOtherPlaceIsAskedAmongPlacesThatSayTheMeasure() {
        val keys = mapOf("height" to listOf("height", "building:height", "building:levels"), "start_date" to listOf("start_date", "building:start_date"))
        for ((key, want) in keys) for (not in listOf(false, true)) {
            val than = Query.Than(key, app.atlas.places.CompareOp.GT, Query.Name("Westerkerk"))
            val ql = OverpassCompiler.compile(Query.and(Query.tags("building"), if (not) Query.Not(than) else than), box)
            val named = ql.lines().filter { "~\"^(name" in it }
            assertTrue("$key, not $not: a name statement\n$ql", named.isNotEmpty())
            for (l in named) assertTrue("$key, not $not: $l asks none of $want\n$ql", want.any { "[\"$it\"]" in l })
            assertEquals("$key, not $not: each key a statement\n$ql", want.toSet(), named.mapNotNull { l -> want.firstOrNull { "[\"$it\"]" in l } }.toSet())
            // the area grown by 50 km, its four numbers
            for (l in named) assertTrue("$key, not $not: $l\n$ql", l.contains("](51.9203398,4.1257595,52.8296602,5.6342405);"))
        }
    }
}
