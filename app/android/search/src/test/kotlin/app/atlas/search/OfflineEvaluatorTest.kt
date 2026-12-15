package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.places.ChangeKind
import app.atlas.places.OpeningHours
import app.atlas.places.TagFilter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.DayOfWeek
import java.time.ZonedDateTime

class OfflineEvaluatorTest {
    private val store get() = Fixtures.store
    private val evaluator by lazy { OfflineEvaluator(store) }
    private val ctx = Fixtures.context().copy(limit = 1000)

    private fun run(q: Query, c: EvalContext = ctx) = evaluator.run(q, c)
    private fun all(filter: String) = store.byTag(TagFilter.parse(filter).keys().first(), null).filter { TagFilter.parse(filter).matches(it.tags) }

    @Test
    fun tagQueriesMatchABruteForceScan() {
        for (text in listOf("amenity=cafe and outdoor_seating=yes", "cuisine~pizza", "amenity~^(bar|pub)$ and not cuisine", "shop=bakery or shop=pastry", "diet:vegan=yes")) {
            val f = TagFilter.parse(text)
            val expected = store.inBox(store.bounds!!).filter { f.matches(it.tags) }.map { it.place.key }.toSet()
            val got = run(Query.Tags(f)).hits.map { it.place.key }.toSet()
            assertEquals(text, expected, got)
            assertTrue(text, expected.isNotEmpty())
        }
    }

    @Test
    fun aNearBKeepsTheNearestBAndItsDistance() {
        val q = QueryParser.parse("cafe near bicycle rental 200m").query
        val hits = run(q).hits
        val rentals = all("amenity=bicycle_rental")
        val cafes = all("amenity=cafe")
        val expected = cafes.filter { c -> rentals.any { it.distanceTo(c.location) <= 200 } }.map { it.place.key }.toSet()
        assertEquals(expected, hits.map { it.place.key }.toSet())
        assertTrue(hits.size >= 5)
        for (h in hits) {
            val n = h.near.single()
            assertEquals(rentals.minOf { it.distanceTo(h.record.location) }, n.distance, 0.01)
            assertTrue(n.distance <= 200)
            assertEquals("bicycle_rental", n.record.tags["amenity"])
        }
        // ranked: closer to the searcher and to the dock comes first
        assertTrue(hits.first().distance!! < 150)
    }

    @Test
    fun aNearBNearCChainFromTheQueryBoard() {
        val rentals = all("amenity=bicycle_rental")
        val parks = all("leisure=park")
        fun expected(dock: Double, park: Double) = all("amenity=cafe").filter { c ->
            rentals.any { it.distanceTo(c.location) <= dock } && parks.any { it.distanceTo(c.location) <= park }
        }.map { it.place.key }.toSet()
        // the board's words, with the defaults (200 m each): around the Westerkerk the parks are a little further
        val board = run(QueryParser.parse("café near a bike dock & a park").query)
        assertEquals(expected(200.0, 200.0), board.hits.map { it.place.key }.toSet())
        // the same chain with its own distances
        val q = QueryParser.parse("café 200 m from a bike dock and 400 m from a park").query
        val chain = (q as Query.Near)
        assertEquals(400.0, chain.maxDistance, 0.0)
        assertEquals(200.0, (chain.subject as Query.Near).maxDistance, 0.0)
        val result = run(q)
        val want = expected(200.0, 400.0)
        assertTrue("some cafés sit between a dock and a park", want.size >= 4)
        assertEquals(want, result.hits.map { it.place.key }.toSet())
        for (h in result.hits) {
            assertEquals(2, h.near.size)
            assertEquals("bicycle_rental", h.near[0].record.tags["amenity"])
            assertEquals("park", h.near[1].record.tags["leisure"])
            // a park is an area: the distance is to its outline's box, never more than to its centre
            assertTrue(h.near[1].distance <= Geo.distance(h.record.location, h.near[1].record.location) + 0.01)
        }
    }

    @Test
    fun notNearExcludes() {
        val q = Query.NotNear(Query.tags("amenity=cafe"), Query.tags("amenity~^(bar|pub)$"), 50.0)
        val bars = all("amenity~^(bar|pub)$")
        val hits = run(Query.and(q, Query.Within(Fixtures.westerkerk, 800.0))).hits
        assertTrue(hits.isNotEmpty())
        for (h in hits) assertTrue(bars.none { it.distanceTo(h.record.location) <= 50 })
        val cafesNearBars = all("amenity=cafe").count { c -> Geo.distance(c.location, Fixtures.westerkerk) <= 800 && bars.any { it.distanceTo(c.location) <= 50 } }
        assertTrue(cafesNearBars > 0)
    }

    @Test
    fun openNowAtAFixedInstant() {
        val q = QueryParser.parse("vegan restaurant open now").query
        val hits = run(q).hits
        assertTrue(hits.size >= 5)
        val at = Fixtures.saturday.toLocalDateTime()
        for (h in hits) {
            assertTrue(h.tags["diet:vegan"] in setOf("yes", "only"))
            // by its own hours, else by its kind's around it, never confirmed
            h.tags["opening_hours"]?.let { assertEquals(true, OpeningHours.parse(it).isOpen(at, context = Nowhere)) } ?: assertTrue(h.hoursInferred)
            assertTrue(h.open!!.isOpen)
        }
        // at four in the morning far fewer are open
        val night = run(q, ctx.copy(now = Fixtures.saturday.withHour(4))).hits
        assertTrue(night.size < hits.size)
        // on Sunday: open at any time of the day
        val sunday = run(Query.and(Query.tags("amenity=restaurant"), Query.OpenAt(OpenTime.OnDay(DayOfWeek.SUNDAY))))
        assertTrue(sunday.total > 50)
    }

    @Test
    fun toiletsUsuallyOpenWhenNoHoursAreMapped() {
        val q = QueryParser.parse("step-free toilet, open now").query
        val hits = run(q).hits
        assertTrue(hits.any { it.place.id == OsmId(OsmType.NODE, 5831919166) }) // Westerkerk WC, no hours mapped
        // step-free is wanted: toilets that say so, then those that do not say, never those that say otherwise
        assertTrue(hits.all { it.tags["wheelchair"] in setOf("yes", "designated") || it.tags["toilets:wheelchair"] == "yes" || it.tags["wheelchair"] == null })
    }

    @Test
    fun withinAreaRouteSortAndLimit() {
        val within = run(Query.and(Query.tags("amenity=cafe"), Query.Within(null, 300.0))).hits
        assertTrue(within.isNotEmpty())
        assertTrue(within.all { it.distance!! <= 300 })
        val box = BBox(4.880, 52.372, 4.886, 52.376)
        val inBox = run(Query.and(Query.tags("amenity=restaurant"), Query.InArea(box))).hits
        assertTrue(inBox.isNotEmpty() && inBox.all { it.record.location in box })
        val nearest = run(Query.Limit(Query.Sort(Query.tags("shop=bakery"), SortBy.DISTANCE), 3)).hits
        assertEquals(3, nearest.size)
        assertTrue(nearest[0].distance!! <= nearest[1].distance!! && nearest[1].distance!! <= nearest[2].distance!!)
        // along the Raadhuisstraat, west to east
        val line = listOf(LatLon(52.3740, 4.8790), LatLon(52.3742, 4.8838), LatLon(52.3737, 4.8905))
        val along = run(Query.and(Query.tags("amenity=restaurant"), Query.AlongRoute(line, 60.0))).hits
        assertTrue(along.isNotEmpty())
        for (h in along) {
            assertTrue((h.along ?: -1.0) >= 0)
            assertTrue(app.atlas.geo.Polyline(line).snap(h.record.location)!!.offset <= 66)
        }
        val open = run(Query.Sort(Query.and(Query.tags("amenity=cafe"), Query.OpenAt(OpenTime.Now)), SortBy.OPEN_LONGEST)).hits
        val closes = open.mapNotNull { it.open?.changesAt }
        assertEquals(closes.sortedDescending(), closes)
    }

    @Test
    fun namesTypesIdsAndBooleanLogic() {
        val kerk = run(Query.Name("westerkrk")).hits
        assertEquals(OsmId(OsmType.WAY, 99205257), kerk.first().place.id)
        val nodes = run(Query.and(Query.tags("amenity=bench"), Query.Type(OsmType.NODE))).hits
        assertTrue(nodes.isNotEmpty() && nodes.all { it.place.id!!.type == OsmType.NODE })
        val one = run(Query.Id(OsmId(OsmType.NODE, 26973327))).hits
        assertEquals(1, one.size)
        val orQ = run(Query.Or(listOf(Query.tags("shop=bakery"), Query.tags("shop=cheese")))).hits
        assertTrue(orQ.any { it.tags["shop"] == "bakery" } && orQ.any { it.tags["shop"] == "cheese" })
        val notQ = run(Query.and(Query.tags("amenity=restaurant"), Query.Not(Query.tags("cuisine~italian|pizza")))).hits
        assertTrue(notQ.none { it.tags["cuisine"]?.contains("pizza") == true || it.tags["cuisine"]?.contains("italian") == true })
        val cat = run(Query.Category("drinks")).hits
        assertTrue(cat.isNotEmpty() && cat.all { it.record.category == "drinks" })
        val group = run(Query.Category("eat")).total
        assertTrue(group > run(Query.Category("restaurants")).total)
        val brand = run(Query.Brand("albertheijn-1cf55d")).hits
        assertEquals(2, brand.size)
        assertFalse(run(Query.Newer(java.time.Instant.parse("2020-01-01T00:00:00Z"))).hits.isNotEmpty())
    }

    @Test
    fun aFailedAlternativeLeavesNoReasonBehind() {
        // the first alternative's café test passes, its wifi test fails; the hit must not claim "amenity=cafe"
        val q = Query.Or(listOf(
            Query.and(Query.tags("amenity=cafe"), Query.tags("internet_access=no_such_value")),
            Query.tags("shop=bakery"),
        ))
        val hits = run(Query.and(q, Query.Within(Fixtures.westerkerk, 600.0))).hits
        assertTrue(hits.isNotEmpty())
        for (h in hits) {
            assertEquals("bakery", h.tags["shop"])
            assertEquals(listOf("shop=bakery"), h.why)
        }
        // categories and brands say so
        assertTrue(run(Query.Category("drinks")).hits.all { "category:drinks" in it.why })
        assertTrue(run(Query.Brand("albertheijn-1cf55d")).hits.all { "brand:albertheijn-1cf55d" in it.why })
    }

    @Test
    fun preferencesRankWithoutFiltering() {
        val plain = run(Query.tags("amenity=cafe")).total
        val withOutlet = run(Query.and(Query.tags("amenity=cafe"), Query.Prefer(Query.tags("outdoor_seating=yes"), 2.0)))
        assertEquals(plain, withOutlet.total)
        val top = withOutlet.hits.take(10)
        assertTrue(top.count { it.tags["outdoor_seating"] == "yes" } >= 7)
    }

    @Test
    fun plansSearchEachStepNearTheLast() {
        val p = QueryParser.parse("quiet café with an outlet, then dinner")
        val results = evaluator.plan(p.steps, ctx.copy(limit = 5))
        assertEquals(2, results.size)
        val cafe = results[0].hits.first()
        val dinner = results[1].hits.first()
        assertEquals("cafe", cafe.tags["amenity"])
        assertEquals("restaurant", dinner.tags["amenity"])
        assertTrue(Geo.distance(cafe.record.location, dinner.record.location) < 300)
    }

    @Test
    fun regionsSpanStoresAndDropDuplicates() {
        val a = PlaceStore.inMemory().also { it.importOverpass(Fixtures.eat) }
        val b = PlaceStore.inMemory().also { it.importOverpass(Fixtures.errands) }
        val c = PlaceStore.inMemory().also { it.importOverpass(Fixtures.eat) }
        val regions = Regions(listOf(a, b, c))
        val r = OfflineEvaluator(regions).run(Query.tags("amenity=cafe"), ctx)
        assertEquals(OfflineEvaluator(a).run(Query.tags("amenity=cafe"), ctx).total, r.total)
        val toilets = OfflineEvaluator(regions).run(Query.tags("amenity=toilets"), ctx).total
        assertTrue(toilets >= OfflineEvaluator(b).run(Query.tags("amenity=toilets"), ctx).total)
        // a chain across regions: cafés (one file) near toilets (another)
        val cross = OfflineEvaluator(regions).run(Query.Near(Query.tags("amenity=cafe"), Query.tags("amenity=toilets"), 100.0), ctx)
        assertTrue(cross.total > 0)
        assertEquals(1, regions.text("westerkerk").count { it.place.id == OsmId(OsmType.NODE, 5831919166) })
        listOf(a, b, c).forEach { it.close() }
    }

    @Test
    fun aLimitBelowOneFindsNothingAndDoesNotThrow() {
        assertEquals(0, run(Query.Limit(Query.tags("amenity=cafe"), -1)).hits.size)
        assertEquals(0, run(Query.Limit(Query.tags("amenity=cafe"), 0)).hits.size)
        assertTrue(run(Query.Limit(Query.tags("amenity=cafe"), -1)).total > 0)
        // the power syntax does not take a count below one
        val p = QueryParser.parse("amenity=cafe limit:-5")
        assertTrue(p.query is Query.Tags)
        assertEquals(listOf("limit:-5"), p.unknown)
        assertTrue(run(p.query).hits.isNotEmpty())
        assertEquals(listOf("sort:sideways"), QueryParser.parse("amenity=cafe sort:sideways").unknown)
    }

    @Test
    fun aNearSetAcrossACountryMissesNothingPolewards() {
        // a frame centred at 49.5° stretches east-west metres by 10% at 54°: the R-tree must look that much wider
        fun place(id: Long, lat: Double, lon: Double, tags: Map<String, String>) =
            app.atlas.model.Place(OsmId(OsmType.NODE, id), LatLon(lat, lon), tags)
        val cafe = place(1, 54.0, 5.0, mapOf("amenity" to "cafe"))
        val east = Geo.destination(cafe.location, 90.0, 195.0)
        val places = listOf(
            cafe,
            place(2, east.lat, east.lon, mapOf("amenity" to "bicycle_rental")),
            place(3, 45.0, 5.0, mapOf("amenity" to "bicycle_rental")),
            place(4, 45.0, 6.0, mapOf("amenity" to "bicycle_rental")),
        )
        val mem = MemoryPlaces(places, country = null)
        val hits = OfflineEvaluator(mem).run(Query.Near(Query.tags("amenity=cafe"), Query.tags("amenity=bicycle_rental"), 200.0), EvalContext(hours = Nowhere)).hits
        assertEquals(1, hits.size)
        assertEquals(195.0, hits.single().near.single().distance, 0.5)
        // and "not near" agrees
        val far = OfflineEvaluator(mem).run(Query.NotNear(Query.tags("amenity=cafe"), Query.tags("amenity=bicycle_rental"), 200.0), EvalContext(hours = Nowhere)).hits
        assertTrue(far.isEmpty())
    }

    @Test
    fun aFailedAlternativeLeavesNoRelevanceBehind() {
        // the first alternative's name test passes (lowering the relevance), its wifi test fails
        val q = Query.Or(listOf(
            Query.and(Query.Name("cafe"), Query.tags("internet_access=no_such_value")),
            Query.tags("amenity=cafe"),
        ))
        val hits = run(Query.and(q, Query.Within(Fixtures.westerkerk, 400.0))).hits
        assertTrue(hits.any { it.record.name()?.lowercase()?.contains("caf") == true })
        for (h in hits) assertEquals(h.toString(), 1.0, h.relevance, 0.0)
    }

    @Test
    fun aNearClauseThatIsNotTheSeedStillMatchesABruteForceJoin() {
        // the cafés are the seed; the parks are fetched once around them, not for every café
        val parks = all("leisure=park")
        val q = Query.and(Query.tags("amenity=cafe"), Query.Near(Query.All, Query.tags("leisure=park"), 150.0), Query.Within(Fixtures.westerkerk, 1_500.0))
        val expected = all("amenity=cafe").filter { c ->
            c.distanceTo(Fixtures.westerkerk) <= 1_500 && parks.any { it.distanceTo(c.location) <= 150 }
        }.map { it.place.key }.toSet()
        assertTrue(expected.size >= 5)
        assertEquals(expected, run(q).hits.map { it.place.key }.toSet())
    }

    /**
     * "Closes before 6" and "opens after 9" are one-sided, at or before and at or after (understanding.tsv's
     * convention), by the day's last closing and first opening: not "within a quarter of an hour of" (the reviewer, 18
     * November, W2). A place closing at five is one that closes before six; one closing at a quarter past six is not.
     */
    @Test
    fun aChangeBeforeOrAfterIsOneSided() {
        fun shop(id: Long, hours: String) = app.atlas.model.Place(
            OsmId(OsmType.NODE, id), LatLon(52.37, 4.88 + id * 1e-4), mapOf("shop" to "clothes", "name" to "S$id", "opening_hours" to hours),
        )
        val mem = MemoryPlaces(listOf(
            shop(1, "Mo-Su 09:00-17:00"), shop(2, "Mo-Su 09:00-18:15"), shop(3, "Mo-Su 09:00-12:00,13:00-21:00"),
            shop(4, "Mo-Su 09:00-17:50"), shop(5, "Mo-Su 09:00-18:00"), shop(6, "Mo-Su 08:00-17:00"),
            shop(7, "Mo-Su 10:00-18:00"), shop(8, "Mo-Su 00:00-02:00,20:00-24:00"), shop(9, "Mo-Su 09:00-17:00+"),
        ), country = null)
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday.withHour(10), hours = Nowhere)
        fun names(text: String) = OfflineEvaluator(mem).run(QueryParser.parse(text, now = at.now).query, at).hits.map { it.record.name() }.toSet()
        // closing at five, ten to six, six, five, six; not a quarter past six, nine after a lunch break, midnight, or an
        // end that is not said
        assertEquals(setOf("S1", "S4", "S5", "S6", "S7"), names("shops that close before 6"))
        // opening at nine, ten, eight in the evening (last night's hours till two are not this day's opening); not eight
        assertEquals(setOf("S1", "S2", "S3", "S4", "S5", "S7", "S8", "S9"), names("shops that open after 9"))
    }

    /**
     * The night does not end at 06:00 sharp (the search maintainer, 19 November, round 1c's point 4): a time asked in
     * the morning before a place's own first opening of that day is the night's too, so a bar that closes at six is
     * one that closes before six or seven; a bakery that opens at six and is asked "before 10am" is on the day's clock.
     * And the carry, the boundary and a day's own rule, which no test held.
     */
    @Test
    fun aMorningTimeBeforeTheFirstOpeningIsTheNights() {
        fun place(id: Long, tag: Pair<String, String>, hours: String) = app.atlas.model.Place(
            OsmId(OsmType.NODE, id), LatLon(52.37, 4.88 + id * 1e-4), mapOf(tag, "name" to "P$id", "opening_hours" to hours),
        )
        val bar = "amenity" to "bar"
        val mem = MemoryPlaces(listOf(
            place(1, bar, "Mo-Su 16:00-23:00"), place(2, bar, "Mo-Su 18:00-01:00"), place(3, bar, "Mo-Su 18:00-02:00"),
            place(4, bar, "Mo-Su 18:00-03:00"), place(5, bar, "Mo-Su 18:00+"), place(6, bar, "Mo-Su 00:00-24:00"),
            place(7, bar, "Mo-Su 22:00-06:00"), place(8, bar, "Mo-Su 16:00-24:00"), place(9, bar, "Mo-Su 00:00-02:00,20:00-24:00"),
            place(10, bar, "24/7"), place(11, bar, "Mo-Fr 18:00-01:00; Sa 18:00-04:00; Su off"),
            place(20, "shop" to "bakery", "Mo-Su 06:00-13:00"), place(21, "shop" to "bakery", "Mo-Su 04:00-23:00"),
            place(22, "shop" to "bakery", "Mo-Su 05:00-23:00"), place(23, "shop" to "bakery", "Mo-Su 06:00-23:00"),
            place(24, "shop" to "bakery", "Mo-Su 07:00-23:30"),
            place(30, "shop" to "clothes", "Mo-Su 09:00-15:00"), place(31, "shop" to "clothes", "Mo-Su 09:00-18:00"),
        ), country = null)
        // a Saturday: P11 keeps its Saturday's hours till four
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday.withHour(10), hours = Nowhere)
        fun names(text: String) = OfflineEvaluator(mem).run(QueryParser.parse(text, now = at.now).query, at).hits.map { it.record.name() }.toSet()
        // before six or seven in the morning: the bars closing at 23:00 to 06:00 and the carried ones, not an open end or
        // one that never closes
        val bySix = setOf("P1", "P2", "P3", "P4", "P7", "P8", "P9", "P11")
        assertEquals(bySix, names("bars that close before 6am"))
        assertEquals(bySix, names("bars that close before 7am"))
        assertEquals(setOf("P1"), names("bars that close before 23:30"))
        // only the morning: a bar that opens at six in the evening does not close "before 4pm"
        assertEquals(emptySet<String>(), names("bars that close before 4pm"))
        // the carry: "16:00-24:00" closes at midnight; "00:00-02:00,20:00-24:00" at two the next night; 24/7 never
        assertEquals(setOf("P1", "P8"), names("bars that close before midnight"))
        assertEquals(setOf("P1", "P2", "P8"), names("bars that close before 1am"))
        assertEquals(setOf("P1", "P2", "P3", "P8", "P9"), names("bars that close before 2am"))
        // a day's own rule: on the Saturday till four, so not before 2am and before 5am
        assertEquals(setOf("P1", "P2", "P3", "P4", "P8", "P9", "P11"), names("bars that close before 5am"))
        // a bakery that opens at six, asked before ten, is on the day's clock; the night's own clock ends at six: before
        // five or 05:59 is the night's for every bakery, before six for the ones that open at it or after it (six and
        // seven, Search's H1: the one open from six till one too), and before 11pm is the day's (one closing at half past eleven does not)
        assertEquals(emptySet<String>(), names("bakeries that close before 10am"))
        assertEquals(setOf("P20", "P21", "P22", "P23", "P24"), names("bakeries that close before 5am"))
        assertEquals(setOf("P20", "P21", "P22", "P23", "P24"), names("bakeries that close before 05:59"))
        assertEquals(setOf("P20", "P23", "P24"), names("bakeries that close before 6am"))
        assertEquals(setOf("P20", "P21", "P22", "P23"), names("bakeries that close before 11pm"))
        // shops in the afternoon as before (a bakery is a shop: the one closing at one is among them)
        assertEquals(setOf("P20", "P30"), names("shops that close before 4pm"))
        assertEquals(setOf("P20", "P30", "P31"), names("shops that close before 6"))
        // "later than 2" reaches the number's own afternoon rule (NaturalParser's afterOpens): no shop here opens at or
        // after 14:00, where every one opens after 02:00
        assertEquals(emptySet<String>(), names("shops that open later than 2"))
    }

    @Test
    fun aClosingAfterMidnightIsOnTheNightsClock() {
        fun bar(id: Long, hours: String) = app.atlas.model.Place(
            OsmId(OsmType.NODE, id), LatLon(52.37, 4.88 + id * 1e-4), mapOf("amenity" to "bar", "name" to "B$id", "opening_hours" to hours),
        )
        val mem = MemoryPlaces(listOf(
            bar(1, "Mo-Su 16:00-23:00"), bar(2, "Mo-Su 18:00-01:00"), bar(3, "Mo-Su 18:00-02:00"),
            bar(4, "Mo-Su 18:00-03:00"), bar(5, "Mo-Su 18:00+"), bar(6, "Mo-Su 00:00-24:00"),
        ), country = null)
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday.withHour(10), hours = Nowhere)
        fun names(text: String) = OfflineEvaluator(mem).run(QueryParser.parse(text, now = at.now).query, at).hits.map { it.record.name() }.toSet()
        // 23:00, 01:00 and 02:00 are before the night's two o'clock; three is after it, an end not said is no
        // closing, and a place open all day and the next does not close
        assertEquals(setOf("B1", "B2", "B3"), names("bars that close before 2am"))
        assertEquals(setOf("B1", "B2"), names("bars that close before 1am"))
        assertEquals(setOf("B1"), names("bars that close before midnight"))
        // and before the evening: only the bar that closes at 23:00, not the ones that close after midnight
        assertEquals(setOf("B1"), names("bars that close before 23:30"))
    }

    private fun hoursPlace(id: Long, tag: Pair<String, String>, hours: String) = app.atlas.model.Place(
        OsmId(OsmType.NODE, id), LatLon(52.37, 4.88 + id * 1e-4), mapOf(tag, "name" to "P$id", "opening_hours" to hours),
    )

    private fun namesAt(mem: MemoryPlaces, now: ZonedDateTime): (String) -> Set<String> {
        val at = EvalContext(location = LatLon(52.37, 4.88), now = now, hours = Nowhere)
        return { text -> OfflineEvaluator(mem).run(QueryParser.parse(text, now = at.now).query, at).hits.mapNotNull { it.record.name() }.toSet() }
    }

    private fun openChips(text: String, now: ZonedDateTime = Fixtures.saturday.withHour(10)) =
        QueryParser.parse(text, now = now).chips.filter { it.kind == ChipKind.OPEN }.map { it.value }

    /**
     * A line's hours in words, as the verdicts write them: "open now", "not open now", "open at 09:00", "open Sunday
     * 09:00", "closes 17:00", "closes 17:00 on Sunday", "closes after 00:00", "closed Sunday".
     */
    private fun hours(text: String, lang: String, now: ZonedDateTime = Fixtures.saturday.withHour(10)): Set<String> {
        val q = QueryParser.parse(text, lang, now = now).query
        val negated = java.util.Collections.newSetFromMap(java.util.IdentityHashMap<Query, Boolean>())
        q.walk { n -> if (n is Query.Not) n.part.walk { negated += it } }
        fun day(d: DayOfWeek) = d.name.lowercase().replaceFirstChar { it.uppercase() }
        val out = LinkedHashSet<String>()
        q.walk { n ->
            when (n) {
                is Query.OpenAt -> out += (if (n in negated) "not open " else "open ") + when (val t = n.time) {
                    OpenTime.Now -> "now"
                    is OpenTime.Today -> "at ${t.time}"
                    is OpenTime.OnDay -> day(t.day) + (t.time?.let { " $it" } ?: "")
                    else -> t.toString()
                }
                is Query.ChangesAt -> out += (if (n.kind == ChangeKind.CLOSES) "closes" else "opens") +
                    when (n.side) { ChangeSide.AT_OR_AFTER -> " after"; ChangeSide.AT_OR_BEFORE -> " before"; null -> "" } +
                    " ${n.at}" + (n.day?.let { " on " + day(it) } ?: "")
                is Query.ClosedOn -> out += "closed " + day(n.day)
                else -> {}
            }
        }
        return out
    }

    /**
     * A place that opens at the time asked has closed before it (Search's H1): "bakeries that close before 6am" finds
     * the one from seven and the one from six, not the one from five; one open from six till one, asked "before 10am",
     * is still on the day's clock.
     */
    @Test
    fun aPlaceThatOpensAtTheTimeAskedHasClosedBeforeIt() {
        val bakery = "shop" to "bakery"
        val mem = MemoryPlaces(listOf(
            hoursPlace(1, bakery, "Mo-Su 05:00-23:00"), hoursPlace(2, bakery, "Mo-Su 06:00-23:00"),
            hoursPlace(3, bakery, "Mo-Su 07:00-23:30"), hoursPlace(4, bakery, "Mo-Su 06:00-13:00"),
        ), country = null)
        val names = namesAt(mem, Fixtures.saturday.withHour(10))
        assertEquals(setOf("P2", "P3", "P4"), names("bakeries that close before 6am"))
        assertEquals(emptySet<String>(), names("bakeries that close before 10am"))
    }

    /**
     * A word of the night after an hour belongs to the hour (Search's H2): 6 to 11 the evening's, 12 midnight, 1 to 5
     * the night's; it is no second ask.
     */
    @Test
    fun aWordOfTheNightAfterAnHourBelongsToTheHour() {
        val bar = "amenity" to "bar"
        val mem = MemoryPlaces(listOf(
            hoursPlace(1, bar, "Mo-Su 10:00-11:00"), hoursPlace(2, bar, "Mo-Su 16:00-22:30"), hoursPlace(3, bar, "Mo-Su 16:00-23:30"),
            hoursPlace(4, bar, "Mo-Su 18:00-01:00"), hoursPlace(5, bar, "Mo-Su 18:00-02:00"), hoursPlace(6, bar, "Mo-Su 18:00-03:00"),
        ), country = null)
        val names = namesAt(mem, Fixtures.saturday.withHour(10))
        val by23 = setOf("P1", "P2")
        val byMidnight = setOf("P1", "P2", "P3")
        val by2 = setOf("P1", "P2", "P3", "P4", "P5")
        assertEquals(by23, names("bars that close before 11pm"))
        assertEquals(byMidnight, names("bars that close before midnight"))
        assertEquals(by2, names("bars that close before 2am"))
        for ((line, twin) in listOf(
            "bars die voor 11 uur 's nachts sluiten" to by23, "bars die voor 12 uur 's nachts sluiten" to byMidnight,
            "Bars die vor 12 Uhr nachts schließen" to byMidnight, "bars that close before 2 at night" to by2,
            "bars that close before 11 at night" to by23,
        )) assertEquals(line, twin, names(line))
        // the night's word is the hour's, not a second ask
        assertEquals(listOf("closes before 23:00"), openChips("bars that close before 11 at night"))
        assertEquals(listOf("closes before 02:00"), openChips("bars that close before 2 at night"))
    }

    /**
     * "Until late" moves no hour (Search's M3): "laat", "spät", "late" and "tard" are no words of the night for H2's
     * rule, and the hour said is the hour to be open at.
     */
    @Test
    fun untilLateMovesNoHour() {
        for ((line, lang, want) in listOf(
            Triple("restaurants vanaf 12 uur tot laat", "nl", "open at 12:00"),
            Triple("Restaurant ab 12 Uhr bis spät", "de", "open at 12:00"),
            Triple("cafés open vanaf 9 tot laat", "nl", "open at 09:00"),
            Triple("Café ab 8 Uhr bis spät", "de", "open at 08:00"),
            Triple("supermarkt open om 8 uur tot laat", "nl", "open at 08:00"),
        )) assertEquals("$lang: $line", setOf(want), hours(line, lang))
        // but "late" with a word of the night or the evening still names the night, and the hour before it is the night's
        val night = listOf(
            "bars that close before 11 late at night" to "en", "bars that close before 11 late night" to "en",
            "Bars die vor 11 Uhr spät abends schließen" to "de", "bars qui ferment avant 11 heures tard le soir" to "fr",
        )
        assertEquals(
            night.associate { (line, lang) -> "$lang: $line" to setOf("closes before 23:00") },
            night.associate { (line, lang) -> "$lang: $line" to hours(line, lang) },
        )
    }

    /**
     * A phrase of "late" with no word of the night or the evening in it moves no hour either (Search's F1): German
     * "lange offen" is open long, so "ab 12 Uhr" stays noon and "ab 8 Uhr" the morning, and alone it is open late still.
     * (The names of the late shops and night pharmacies, "Spätkauf" and "nachtapotheek", were here too: since Search's
     * G8 such a name makes the hour beside it the night's and keeps its kind, below.)
     */
    @Test
    fun aLatePhraseWithNoWordOfTheNightMovesNoHour() {
        for ((line, lang, want) in listOf(
            Triple("Restaurant ab 12 Uhr lange offen", "de", "open at 12:00"),
            Triple("Café ab 8 Uhr lange offen", "de", "open at 08:00"),
            Triple("Bars die lange offen haben", "de", "open Late"),
        )) assertEquals("$lang: $line", setOf(want), hours(line, lang))
    }

    /**
     * A late shop's or a night pharmacy's name keeps its kind beside an hour, and the hour is the night's (Search's G8):
     * an hour that may be either half of the day, or 12, right before such a name or right after it is the night's by
     * H2's hours (6 to 11 the evening's, 12 midnight, 1 to 5 stay), whatever the name's words; "at 11 night shop" lost
     * the shops and "om 11 uur nachtapotheek" was the morning's. An hour that says its half of the day keeps it.
     */
    @Test
    fun aNightShopsNameKeepsItsKindAndTheHourIsTheNights() {
        val shop = "convenience"
        val pharmacy = "value=pharmacy"
        for ((line, lang, kind, want) in listOf(
            listOf("at 11 night shop", "en", shop, "open at 23:00"),
            listOf("at 11 night pharmacy", "en", pharmacy, "open at 23:00"),
            listOf("at 2 night shop", "en", shop, "open at 02:00"),
            listOf("at 12 night shop", "en", shop, "open at 00:00"),
            listOf("om 11 uur nachtapotheek", "nl", pharmacy, "open at 23:00"),
            listOf("om 10 uur avondwinkel", "nl", shop, "open at 22:00"),
            listOf("um 11 Uhr Spätkauf", "de", shop, "open at 23:00"),
            listOf("um 11 Uhr Nachtapotheke", "de", pharmacy, "open at 23:00"),
            listOf("à 11 h pharmacie de nuit", "fr", pharmacy, "open at 23:00"),
            // the other order reads alike
            listOf("night pharmacy at 11", "en", pharmacy, "open at 23:00"),
            listOf("nachtapotheek om 11 uur", "nl", pharmacy, "open at 23:00"),
            listOf("Spätkauf um 11 Uhr", "de", shop, "open at 23:00"),
            listOf("Nachtapotheke um 11 Uhr", "de", pharmacy, "open at 23:00"),
            listOf("pharmacie de nuit à 11 h", "fr", pharmacy, "open at 23:00"),
            // as before: an hour that says its half of the day, and a name with no hour
            listOf("om 23 uur nachtapotheek", "nl", pharmacy, "open at 23:00"),
            listOf("at 11 am night pharmacy", "en", pharmacy, "open at 11:00"),
            listOf("night pharmacy", "en", pharmacy, "open Late"),
        )) {
            val q = QueryParser.parse(line, lang, now = Fixtures.saturday.withHour(10)).query
            assertTrue("$lang: $line: $q", kind in "$q")
            assertEquals("$lang: $line", setOf(want), hours(line, lang))
        }
    }

    /**
     * A "Notapotheke" is the pharmacy on duty, by day too (a Sunday at 11), not a night's name (Search's H2): beside an
     * hour it is the pharmacies open at that hour as typed; alone, the pharmacies open now, as "Notdienstapotheke" is,
     * also where the hours are asked. A "Nachtapotheke" keeps the night's hour (G8, above).
     */
    @Test
    fun aNotapothekeIsThePharmacyOnDutyNotANightsName() {
        for ((line, want) in listOf(
            "um 11 Uhr Notapotheke" to "open at 11:00", "Notapotheke um 11 Uhr" to "open at 11:00",
            "Notapotheke" to "open now", "Notapotheken" to "open now",
            "Notapotheke Öffnungszeiten" to "open now", "Notapotheken Öffnungszeiten" to "open now",
        )) {
            val p = QueryParser.parse(line, "de", now = Fixtures.saturday.withHour(10))
            assertTrue("$line: the pharmacy: ${p.query}", "value=pharmacy" in "${p.query}")
            assertEquals(line, setOf(want), hours(line, "de"))
            assertEquals(line, if ("Öffnungszeiten" in line) Ask.HOURS else Ask.LIST, p.ask)
            var area = false
            p.query.walk { if (it is Query.InArea) area = true }
            assertFalse("$line: no area: ${p.query}", area)
        }
    }

    /**
     * A bare 1 to 4 with a verb of closing (Search's H3): the afternoon's, but a bar's is the night's; the chip says the
     * hour taken.
     */
    @Test
    fun aBareHourOfClosingIsTheAfternoonsButABarsIsTheNights() {
        val mem = MemoryPlaces(listOf(
            hoursPlace(1, "shop" to "clothes", "Mo-Su 09:00-15:00"), hoursPlace(2, "shop" to "clothes", "Mo-Su 09:00-18:00"),
            hoursPlace(3, "amenity" to "bar", "Mo-Su 18:00-03:00"), hoursPlace(4, "amenity" to "bar", "Mo-Su 18:00-05:00"),
        ), country = null)
        val names = namesAt(mem, Fixtures.saturday.withHour(10))
        assertEquals(setOf("P1"), names("shops that close before 4pm"))
        assertEquals(setOf("P1"), names("shops that close before 4"))
        assertEquals(setOf("P3"), names("bars that close before 4am"))
        assertEquals(setOf("P3"), names("bars that close before 4"))
        assertEquals(listOf("closes before 16:00"), openChips("what closes before 4"))
        assertEquals(listOf("closes before 16:00"), openChips("shops that close before 4"))
        assertEquals(listOf("closes before 04:00"), openChips("bars that close before 4"))
    }

    /** "Close before" asked between midnight and the hour looks at the night under way (Search's H4). */
    @Test
    fun aCloseBeforeAskedInTheNightLooksAtTheNightUnderWay() {
        val bar = "amenity" to "bar"
        // Friday night till half past one; Saturday night till one; every night till four
        val mem = MemoryPlaces(listOf(
            hoursPlace(1, bar, "Fr 18:00-01:30; Sa off"), hoursPlace(2, bar, "Fr off; Sa 18:00-01:00"), hoursPlace(3, bar, "Mo-Su 18:00-04:00"),
        ), country = null)
        // Saturday 00:30: Friday's night is under way
        assertEquals(setOf("P1"), namesAt(mem, Fixtures.saturday.withHour(0).withMinute(30))("bars that close before 2"))
        // Saturday 10:00: the coming night
        assertEquals(setOf("P2"), namesAt(mem, Fixtures.saturday.withHour(10))("bars that close before 2"))
    }

    /** "Open after midnight" is closing at or after it, not open at 01:00 (Search's H5). */
    @Test
    fun openAfterMidnightIsClosingAtOrAfterIt() {
        val bar = "amenity" to "bar"
        val mem = MemoryPlaces(listOf(
            hoursPlace(1, bar, "Mo-Su 16:00-23:00"), hoursPlace(2, bar, "Mo-Su 18:00-01:00"), hoursPlace(3, bar, "Mo-Su 18:00-03:00"),
            hoursPlace(4, bar, "24/7"), hoursPlace(5, bar, "Mo-Su 18:00+"),
        ), country = null)
        val names = namesAt(mem, Fixtures.saturday.withHour(10))
        val late = setOf("P2", "P3", "P4")
        for (line in listOf("bars open after midnight", "bars open na middernacht", "bars after midnight"))
            assertEquals(line, late, names(line))
        assertEquals(listOf("closes after 00:01"), openChips("bars open after midnight"))
    }

    /**
     * After midnight is after it (Search's M8): the bars that close at 24:00 are not open after midnight; the one open
     * until 01:00 is.
     */
    @Test
    fun afterMidnightIsAfterIt() {
        val bar = "amenity" to "bar"
        val mem = MemoryPlaces(listOf(hoursPlace(1, bar, "Mo-Su 16:00-24:00"), hoursPlace(2, bar, "Mo-Su 20:00-24:00"), hoursPlace(3, bar, "Mo-Su 18:00-01:00")), country = null)
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday.withHour(10), hours = Nowhere)
        for ((line, lang) in listOf("bars open after midnight" to "en", "bars ouverts après minuit" to "fr", "bars open na middernacht" to "nl")) {
            assertEquals("$lang: $line", setOf("closes after 00:01"), hours(line, lang))
            val names = OfflineEvaluator(mem).run(QueryParser.parse(line, lang, now = at.now).query, at).hits.mapNotNull { it.record.name() }.toSet()
            assertEquals("$lang: $line", setOf("P3"), names)
        }
    }

    /**
     * An open word after its time is that time's word, never a second "open now" (Search's M2): each line reads as "bars
     * open after midnight" reads, a closing after midnight and no "open now".
     */
    @Test
    fun anOpenWordAfterItsTimeIsThatTimesWord() {
        val twin = hours("bars open after midnight", "en")
        assertTrue("$twin", twin.single().startsWith("closes after 00:0"))
        for ((line, lang) in listOf(
            "bars na middernacht open" to "nl", "bars die na middernacht open zijn" to "nl", "Bars nach Mitternacht geöffnet" to "de",
            "Bars, die nach Mitternacht geöffnet haben" to "de", "Kneipen die nach Mitternacht offen haben" to "de",
        )) {
            val read = hours(line, lang)
            assertFalse("$lang: $line: $read", "open now" in read)
            assertEquals("$lang: $line", twin, read)
        }
    }

    @Test
    fun aBranchWithoutHoursKeepsItsBrandsUnconfirmed() {
        fun branch(id: Long, lon: Double, hours: String?) = app.atlas.model.Place(
            OsmId(OsmType.NODE, id), LatLon(52.37, lon),
            mapOf("amenity" to "cafe", "name" to "Starbucks", "brand" to "Starbucks", "brand:wikidata" to "Q37158") +
                (hours?.let { mapOf("opening_hours" to it) } ?: emptyMap()),
        )
        val mem = MemoryPlaces(listOf(branch(1, 4.88, "Mo-Su 07:00-21:00"), branch(2, 4.885, "Mo-Su 07:00-21:00"), branch(3, 4.89, "Mo-Su 08:00-20:00"), branch(4, 4.895, null)), country = null)
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday, hours = Nowhere)
        val q = Query.and(Query.Brand("starbucks-795f60"), Query.OpenAt(OpenTime.Now))
        val hits = OfflineEvaluator(mem).run(q, at).hits
        assertEquals(4, hits.size)
        val bare = hits.single { it.place.id == OsmId(OsmType.NODE, 4) }
        assertTrue(bare.hoursInferred && bare.open!!.isOpen)
        assertTrue(hits.filter { it !== bare }.none { it.hoursInferred })
        // at ten at night it is closed, as they are
        assertTrue(OfflineEvaluator(mem).run(q, at.copy(now = Fixtures.saturday.withHour(22))).hits.isEmpty())
    }

    /**
     * The search maintainer's contract for batch 2 (19 November, `verdict-1b-search.md`'s foot): each line reads as
     * its English twin reads: the same query, the same chips (kind and symbol), no word left over, and so the same
     * places among W2's shops and bars.
     */
    private object Twins {
        fun place(id: Long, tag: Pair<String, String>, hours: String) = app.atlas.model.Place(
            OsmId(OsmType.NODE, id), LatLon(52.37, 4.88 + id * 1e-4), mapOf(tag, "name" to "P$id", "opening_hours" to hours),
        )
        private val shop = "shop" to "clothes"
        private val bar = "amenity" to "bar"
        val mem = MemoryPlaces(listOf(
            place(1, shop, "Mo-Su 09:00-17:00"), place(2, shop, "Mo-Su 09:00-18:15"), place(3, shop, "Mo-Su 09:00-12:00,13:00-21:00"),
            place(4, shop, "Mo-Su 09:00-17:50"), place(5, shop, "Mo-Su 09:00-18:00"), place(6, shop, "Mo-Su 08:00-17:00"),
            place(7, shop, "Mo-Su 10:00-18:00"), place(8, shop, "Mo-Su 00:00-02:00,20:00-24:00"), place(9, shop, "Mo-Su 09:00-17:00+"),
            place(21, bar, "Mo-Su 16:00-23:00"), place(22, bar, "Mo-Su 18:00-01:00"), place(23, bar, "Mo-Su 18:00-02:00"),
            place(24, bar, "Mo-Su 18:00-03:00"), place(25, bar, "Mo-Su 18:00+"), place(26, bar, "Mo-Su 00:00-24:00"),
        ), country = null)
        val at = EvalContext(location = LatLon(52.37, 4.88), now = Fixtures.saturday.withHour(10), hours = Nowhere)

        fun read(text: String, lang: String): String {
            val p = QueryParser.parse(text, lang, now = at.now)
            val names = OfflineEvaluator(mem).run(p.query, at).hits.mapNotNull { it.record.name() }.sorted()
            return "${p.query} | ${p.chips.map { "${it.kind}:${it.symbol}" }} | unknown ${p.unknown} | $names"
        }

        fun assertAsTwin(twin: String, vararg lines: Pair<String, String>) {
            val want = read(twin, "en")
            for ((lang, t) in lines) assertEquals("$lang: $t", want, read(t, lang))
        }
    }

    @Test
    fun aClosingAtATimeWithTheVerbAtTheEndReadsAsItsTwin() {
        Twins.assertAsTwin("shops that close at 18:00", "nl" to "winkels die om 18 uur sluiten", "de" to "Geschäfte die um 18 Uhr schließen")
    }

    @Test
    fun aClosingBeforeATimeWithAJoinedOrSplitVerbReadsAsItsTwin() {
        Twins.assertAsTwin(
            "shops that close before 18:00",
            "nl" to "winkels die voor 18 uur dichtgaan", "de" to "Läden die vor 18 Uhr zumachen", "fr" to "magasins fermant avant 18h",
        )
    }

    @Test
    fun anOpeningAfterATimeWithAJoinedOrSplitVerbReadsAsItsTwin() {
        Twins.assertAsTwin("shops that open after 9:00", "de" to "Läden die nach 9 Uhr aufmachen", "nl" to "winkels die na 9 uur open gaan")
    }

    @Test
    fun aWordOfTheNightBetweenTheTimeAndItsVerbReadsAsItsTwin() {
        Twins.assertAsTwin("bars that close before 2am", "nl" to "bars die voor 2 uur 's nachts sluiten", "de" to "Bars die vor 2 Uhr nachts schließen")
    }

    /** Search's S2: a time the open word before it took is that opening's, and waits for no verb after it. */
    @Test
    fun aTimeThatAlreadyHasItsWordWaitsForNoVerb() {
        Twins.assertAsTwin("shops open at 9 and closing at 17", "en" to "shops open at 9 closing at 17", "en" to "shop open at 9 closing at 17",
            "en" to "shops open at 9 closing at 5")
        assertTrue(Twins.read("shops open at 9 and closing at 17", "en"), "P1" in Twins.read("shops open at 9 and closing at 17", "en").substringAfterLast("|"))
        Twins.assertAsTwin("shops open at 8 and closing at 20", "fr" to "magasins ouvert à 8h fermeture à 20h")
    }

    /**
     * Two times, each with its word (Search's M1): a time before a verb of closing that has a time of its own after it
     * waits for no verb; it is the opening's, and the verb's time is the closing's, as today's app reads them. "Shops
     * open at 9 closing at 17" and its three twins read right before this and stay.
     */
    @Test
    fun twoTimesEachWithItsWord() {
        val nineToFive = setOf("closes 17:00", "open at 09:00")
        val sunday = setOf("closes 17:00 on Sunday", "open Sunday 09:00")
        for ((line, lang, want) in listOf(
            Triple("shops open from 9am closing at 5pm", "en", nineToFive),
            Triple("winkels open vanaf 9 uur sluiten om 17 uur", "nl", nineToFive),
            Triple("shops open on sunday at 9 closing at 17", "en", sunday),
            // asked on a Saturday
            Triple("shops open tomorrow at 9 closing at 17", "en", sunday),
            Triple("shops open at 9 closing at 17", "en", nineToFive),
            Triple("shop open at 9 closing at 17", "en", nineToFive),
            Triple("shops open at 9 and closing at 17", "en", nineToFive),
            Triple("shops open at 9 closing at 5", "en", nineToFive),
        )) assertEquals("$lang: $line", want, hours(line, lang))
    }

    /** Search's S6: a verb of opening with no time is open now, as "die open zijn" is. */
    @Test
    fun aVerbOfOpeningLeftWithNoTimeIsOpenNow() {
        for ((lang, twin, line) in listOf(
            Triple("nl", "cafés die open zijn", "cafés die open gaan"), Triple("nl", "winkels die open zijn", "winkels die opengaan"),
            Triple("de", "Läden die offen haben", "Läden die aufmachen"),
        )) {
            assertEquals("$lang: $line", Twins.read(twin, lang), Twins.read(line, lang))
            assertTrue("$lang: $twin is open now: ${Twins.read(twin, lang)}", "OpenAt(time=Now" in Twins.read(twin, lang))
        }
    }

    /** A negated verb of opening, with no time, is closed now (Search's M7), as "shops that don't open" reads. */
    @Test
    fun aNegatedVerbOfOpeningIsClosedNow() {
        assertEquals(setOf("not open now"), hours("shops that don't open", "en"))
        for ((line, lang) in listOf("winkels die niet opengaan" to "nl", "Läden die nicht aufmachen" to "de", "cafés die niet open gaan" to "nl"))
            assertEquals("$lang: $line", setOf("not open now"), hours(line, lang))
    }

    /** The night's clock and the day's meet at noon (Search's S8): "before 11:59" is the night's, "before 12:00" the day's. */
    @Test
    fun theNightsClockEndsAtNoon() {
        val bars = Twins.mem
        val at = Twins.at
        fun names(text: String) = OfflineEvaluator(bars).run(QueryParser.parse(text, now = at.now).query, at).hits.mapNotNull { it.record.name() }.toSet()
        assertEquals(setOf("P21", "P22", "P23", "P24"), names("bars that close before 11:59"))
        assertEquals(emptySet<String>(), names("bars that close before 12:00"))
    }

    /**
     * "Rated 4 or more" takes a rating from 0 to 5 alone (Search's G4): the context's own reads [PlaceRating], so a place
     * rated "Infinity", "1e20" or "37" is unrated there, as one rated "NaN" or "-1"; one rated "4.5" passes as before.
     */
    @Test
    fun ratedTakesOnlyARating() {
        val places = listOf("4.5", "Infinity", "NaN", "1e20", "-1", "37").mapIndexed { i, v ->
            app.atlas.model.Place(OsmId(OsmType.NODE, 960_001L + i), LatLon(52.37 + i * 0.0001, 4.88), mapOf("amenity" to "restaurant", "name" to "R$v"), extra = mapOf("rating" to v))
        }
        val hits = OfflineEvaluator(MemoryPlaces(places, country = null)).run(
            Query.And(listOf(Query.tags("amenity=restaurant"), Query.Rated(app.atlas.places.CompareOp.GE, 4.0))), EvalContext(hours = Nowhere),
        ).hits
        assertEquals(listOf("R4.5"), hits.map { it.record.name() })
    }
}
