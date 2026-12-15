package app.atlas.search

import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.places.TagFilter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.DayOfWeek
import java.time.LocalTime

class QueryParserTest {
    private fun parse(text: String, lang: String = "en") = QueryParser.parse(text, lang, Fixtures.saturday)

    /** Every tag filter in the query, as text. */
    private fun filters(q: Query): List<String> {
        val out = ArrayList<String>()
        q.walk { if (it is Query.Tags) out += it.filter.toText() }
        return out
    }

    private inline fun <reified T : Query> find(q: Query): List<T> {
        val out = ArrayList<T>()
        q.walk { if (it is T) out += it }
        return out
    }

    @Test
    fun boardExamples() {
        val plan = parse("quiet café with an outlet, then dinner")
        assertEquals(2, plan.steps.size)
        assertTrue(plan.isPlan)
        assertTrue(filters(plan.steps[0]).contains("amenity=cafe"))
        assertEquals(2, find<Query.Prefer>(plan.steps[0]).size) // quiet and outlet rank, they do not filter
        assertEquals(listOf("amenity=restaurant"), filters(plan.steps[1]))
        assertEquals(listOf("café", "quiet", "outlet", "dinner"), plan.chips.map { it.label })
        assertEquals(listOf(0, 0, 0, 1), plan.chips.map { it.step })

        val dock = parse("café 200 m from a bike dock")
        val near = dock.query as Query.Near
        assertEquals(200.0, near.maxDistance, 0.0)
        assertEquals(listOf("amenity=bicycle_rental"), filters(near.other))
        assertEquals(listOf(ChipKind.KIND, ChipKind.DISTANCE, ChipKind.KIND), dock.chips.map { it.kind })
        assertEquals(listOf(0, 1, 1), dock.chips.map { it.row })

        val toilet = parse("step-free toilet, open now")
        assertEquals(1, toilet.steps.size)
        assertTrue(filters(toilet.query).any { "wheelchair" in it })
        assertEquals(OpenTime.Now, find<Query.OpenAt>(toilet.query).single().time)
        assertTrue(toilet.structured)
    }

    @Test
    fun queryBoardChain() {
        val p = parse("wifi café near a bike dock & a park")
        val outer = p.query as Query.Near
        val inner = outer.subject as Query.Near
        assertEquals(listOf("leisure=park"), filters(outer.other))
        assertEquals(listOf("amenity=bicycle_rental"), filters(inner.other))
        assertTrue(filters(inner.subject).any { it.startsWith("internet_access") })
        // ☕ café + wifi, then ↳ 200 m 🚲 dock, ↳ 200 m 🌲 park
        assertEquals(listOf(0, 0, 1, 1, 2, 2), p.chips.map { it.row })
        assertEquals("maki-cafe", p.chips[0].symbol)
        assertEquals("ui-wifi", p.chips[1].symbol)
        assertEquals("maki-park", p.chips.last().symbol)
    }

    @Test
    fun distancesAfterTheNearThingAndWithin() {
        val p = parse("cafe near bicycle rental 200m")
        assertEquals(200.0, (p.query as Query.Near).maxDistance, 0.0)
        val within = parse("cafe within 500 m")
        assertEquals(500.0, find<Query.Within>(within.query).single().radius, 0.0)
        val walk = parse("restaurant 5 min walk")
        // the minutes Travel gives back, not 80 m a minute (the reviewer's W6)
        assertEquals(Travel.metres(5.0, TravelMode.WALK), find<Query.Within>(walk.query).single().radius, 0.0)
        val bike = parse("supermarket within 10 minutes by bike")
        assertEquals(Travel.metres(10.0, TravelMode.BIKE), find<Query.Within>(bike.query).single().radius, 0.0)
        val far = parse("café not near a bar")
        assertTrue(far.query is Query.NotNear)
    }

    @Test
    fun propertiesAndOpeningTimes() {
        val vegan = parse("vegan restaurant open now")
        assertEquals(listOf("amenity=restaurant", "diet:vegan~^(yes|only)$"), filters(vegan.query))
        assertEquals(OpenTime.Now, find<Query.OpenAt>(vegan.query).single().time)
        assertTrue(filters(parse("toilets wheelchair").query).any { it.startsWith("wheelchair") })
        assertEquals(OpenTime.OnDay(DayOfWeek.SUNDAY), find<Query.OpenAt>(parse("supermarket open sunday").query).single().time)
        assertEquals(OpenTime.Today(LocalTime.of(23, 0)), find<Query.OpenAt>(parse("bar open at 23:00").query).single().time)
        assertEquals(OpenTime.Today(LocalTime.of(22, 0)), find<Query.OpenAt>(parse("restaurant open 10pm").query).single().time)
        assertEquals(OpenTime.Tonight, find<Query.OpenAt>(parse("pizza tonight").query).single().time)
        // tomorrow is Sunday when today is Saturday
        assertEquals(OpenTime.OnDay(DayOfWeek.SUNDAY), find<Query.OpenAt>(parse("bakery open tomorrow").query).single().time)
        val pizza = parse("pizza")
        assertTrue(filters(pizza.query).contains("cuisine=pizza"))
        // without: a wish that it says no, so those that do not say stay, unsure
        val notTerrace = parse("café without terrace")
        assertEquals(TagFilter.parse("outdoor_seating=no"), (find<Query.Want>(notTerrace.query).single().part as Query.Tags).filter)
        val sorted = parse("3 bakeries nearest")
        assertTrue(sorted.query is Query.Limit)
        assertEquals(SortBy.DISTANCE, ((sorted.query as Query.Limit).query as Query.Sort).by)
    }

    @Test
    fun dutch() {
        assertEquals(listOf("amenity=pharmacy"), filters(parse("apotheek", "nl").query))
        val open = parse("apotheek nu open", "nl")
        assertEquals("nl", open.language)
        assertEquals(OpenTime.Now, find<Query.OpenAt>(open.query).single().time)
        val p = parse("café met wifi en terras bij een fietsverhuur", "nl")
        val near = p.query as Query.Near
        assertEquals(listOf("amenity=bicycle_rental"), filters(near.other))
        assertTrue(filters(near.subject).containsAll(listOf("amenity=cafe", "outdoor_seating=yes")))
        val within = parse("restaurant binnen 200 m van een park", "nl").query as Query.Near
        assertEquals(200.0, within.maxDistance, 0.0)
        val buurt = parse("vegetarisch restaurant in de buurt", "nl")
        assertEquals(1000.0, find<Query.Within>(buurt.query).single().radius, 0.0)
        assertTrue(buurt.unknown.isEmpty())
        val toilet = parse("rolstoeltoegankelijk toilet", "nl")
        assertTrue(filters(toilet.query).any { it.startsWith("wheelchair") })
    }

    @Test
    fun germanAndFrench() {
        assertEquals(listOf("amenity=pharmacy"), filters(parse("Apotheke", "de").query))
        val de = parse("Restaurant mit Terrasse in der Nähe", "de")
        assertEquals("de", de.language)
        assertTrue(filters(de.query).contains("outdoor_seating=yes"))
        assertEquals(1, find<Query.Within>(de.query).size)
        val nahe = parse("Café mit WLAN nahe Fahrradverleih", "de")
        assertTrue(nahe.query is Query.Near)
        val fr = parse("café avec wifi près d'une location de vélos", "fr")
        assertEquals("fr", fr.language)
        assertTrue(fr.query is Query.Near)
        val ouvert = parse("pharmacie ouverte", "fr")
        assertEquals(OpenTime.Now, find<Query.OpenAt>(ouvert.query).single().time)
    }

    @Test
    fun askBoardSentence() {
        val p = parse("A quiet café with an outlet, charge the car nearby, then the 20:00 film with cheap parking and a late ramen.")
        assertEquals(4, p.steps.size)
        assertTrue(filters(p.steps[0]).contains("amenity=cafe"))
        // the outlet is a want: few cafés map their sockets
        assertTrue(find<Query.Want>(p.steps[0]).any { w -> filters(w.part).any { it.startsWith("power_supply") } })
        assertTrue(filters(p.steps[1]).contains("amenity=charging_station"))
        assertEquals(OpenTime.Today(LocalTime.of(20, 0)), find<Query.OpenAt>(p.steps[2]).single().time)
        assertTrue(p.steps[2] is Query.Near)
        assertTrue(filters(p.steps[3]).contains("cuisine=ramen"))
        assertEquals(OpenTime.Late, find<Query.OpenAt>(p.steps[3]).single().time)
        assertTrue(p.unknown.isEmpty())
    }

    @Test
    fun chipsKnowWhereTheirWordsAre() {
        // the Ask board highlights the words in place: "A ▢quiet▢ ▢café▢ with an ▢outlet▢, …"
        val text = "A quiet café with an outlet, charge the car nearby, then the 20:00 film with cheap parking and a late ramen."
        val p = parse(text)
        val said = p.chips.filter { it.span != null }.associate { it.label to text.substring(it.span!!.first, it.span!!.last + 1) }
        assertEquals("café", said["café"])
        assertEquals("quiet", said["quiet"])
        assertEquals("outlet", said["outlet"])
        assertEquals("charge the car", said["charge the car"])
        assertEquals("nearby", said["nearby"])
        assertEquals("20:00", said["20:00"])
        assertEquals("film", said["film"])
        assertEquals("cheap", said["cheap"])
        assertEquals("late", said["late"])
        assertEquals("ramen", said["ramen"])
        // spans keep the user's case and accents; labels are lower case
        val nl = parse("Apotheek nu open in de Jordaan", "nl")
        val area = nl.chips.single { it.kind == ChipKind.AREA }
        assertEquals("Jordaan", area.label)
        assertEquals("Jordaan", nl.text.substring(area.start, area.end))
        val kind = nl.chips.first { it.kind == ChipKind.KIND }
        assertEquals("Apotheek", nl.text.substring(kind.start, kind.end))
        val open = nl.chips.single { it.kind == ChipKind.OPEN }
        assertEquals("nu open", nl.text.substring(open.start, open.end))
        // a distance said before the kind, and one made up (the default 200 m) that has no words
        val dock = parse("café 200 m from a bike dock")
        val d = dock.chips.single { it.kind == ChipKind.DISTANCE }
        assertEquals("200 m", dock.text.substring(d.start, d.end))
        val plain = parse("café near a park").chips.single { it.kind == ChipKind.DISTANCE }
        assertEquals(null, plain.span)
        // power syntax chips stand for filters, not for words in place
        assertTrue(parse("amenity=toilets wheelchair=yes open now").chips.all { it.span == null })
    }

    @Test
    fun powerSyntaxPropertiesReadAsProperties() {
        val p = parse("amenity=toilets wheelchair=yes")
        assertEquals(listOf(ChipKind.KIND, ChipKind.PROPERTY), p.chips.map { it.kind })
        assertEquals("ui-wheelchair", p.chips[1].symbol)
        val c = parse("amenity=cafe and outdoor_seating=yes")
        assertEquals(listOf(ChipKind.KIND, ChipKind.PROPERTY), c.chips.map { it.kind })
    }

    @Test
    fun anInstantReadsOnLocalClocks() {
        val t = OpenTime.at(java.time.Instant.parse("2026-10-10T20:00:00Z"), Fixtures.amsterdam)
        assertEquals(OpenTime.At(java.time.LocalDateTime.of(2026, 10, 10, 22, 0)), t)
    }

    @Test
    fun brandsAreasAndUnknownWords() {
        val ah = parse("albert heijn")
        assertTrue(ah.query is Query.Brand)
        assertEquals("logo-albertheijn", ah.chips.single().symbol)
        val inAms = parse("pizza in Amsterdam")
        assertEquals("Amsterdam", find<Query.InArea>(inAms.query).single().name)
        val jordaan = parse("bakery in de Jordaan", "nl")
        assertEquals("Jordaan", find<Query.InArea>(jordaan.query).single().name)
        val name = parse("westerkerk")
        assertTrue(name.steps.isEmpty())
        assertEquals(listOf("westerkerk"), name.unknown)
        assertEquals(0.0, name.confidence, 0.0)
        assertFalse(name.structured)
        // two kinds side by side could be a name ("Café Molen"): read, but not surely a query
        val half = parse("café molen")
        assertFalse(half.structured)
        // a word after a kind may be where it is ("boulangerie amsterdam"); read again without, when no such place is known
        assertEquals("zwqx", parse("café zwqx").guessedArea)
        val unknownWord = QueryParser.parse("café zwqx", "en", guessAreas = false)
        assertEquals(listOf("zwqx"), unknownWord.unknown)
        assertTrue(unknownWord.confidence < 0.6)
    }

    @Test
    fun powerSyntax() {
        val a = parse("amenity=cafe and outdoor_seating=yes")
        assertEquals(QuerySyntax.POWER, a.syntax)
        assertEquals(Query.Tags(TagFilter.parse("amenity=cafe and outdoor_seating=yes")), a.query)
        assertEquals(listOf("maki-cafe", "ui-sun"), a.chips.map { it.symbol })
        assertEquals(Query.Tags(TagFilter.Matches("cuisine", "pizza")), parse("cuisine~pizza").query)
        val near = parse("shop=bicycle near amenity=bicycle_rental 200m").query as Query.Near
        assertEquals(200.0, near.maxDistance, 0.0)
        assertEquals(Query.tags("amenity=bicycle_rental"), near.other)
        val toilets = parse("amenity=toilets wheelchair=yes open now").query
        assertEquals(OpenTime.Now, find<Query.OpenAt>(toilets).single().time)
        val socket = parse("\"socket:type2_combo:output\">=150kW").query as Query.Tags
        assertTrue(socket.filter is TagFilter.Compare)
        assertEquals(2000.0, find<Query.Within>(parse("amenity=charging_station within 2km").query).single().radius, 0.0)
        val of = find<Query.Within>(parse("amenity=cafe within 300 m of 52.3745, 4.8838").query).single()
        assertNotNull(of.center)
        assertEquals("Amsterdam", find<Query.InArea>(parse("amenity=cafe in Amsterdam").query).single().name)
        assertEquals(1000.0, find<Query.Within>(parse("amenity=cafe around me").query).single().radius, 0.0)
        assertEquals(OsmType.NODE, find<Query.Type>(parse("type:node amenity=bench").query).single().type)
        assertEquals(OsmId(OsmType.NODE, 123), (parse("id:n123").query as Query.Id).id)
        assertEquals(1, find<Query.Newer>(parse("amenity=cafe newer:2026-01-01").query).size)
        val chain = parse("amenity=cafe near park 150m not near amenity=bar 50m")
        val notNear = chain.query as Query.NotNear
        assertEquals(50.0, notNear.minDistance, 0.0)
        val park = notNear.subject as Query.Near
        assertEquals(150.0, park.maxDistance, 0.0)
        assertEquals(Query.tags("leisure=park"), park.other)
        val limited = parse("amenity=cafe sort:distance limit:5").query
        assertEquals(5, (limited as Query.Limit).count)
    }

    /**
     * Search's G7: a distance typed after tag syntax is a number as typed, and no farther than two places on Earth are
     * apart. "NaN" threw from the chip (`roundToInt`), "Infinity" and "1e20" said "2147483647 m" or "2.147483647E8 km",
     * "-5" said "-5000 m" and found nothing; each is now no distance, its words left as words. A run of digits beyond the
     * Earth's farthest is that far, the whole Earth, and "2 km" reads as before.
     */
    @Test
    fun aDistanceThatIsNoNumberIsNoDistance() {
        val said = Regex("""(around me|[0-9]+ m|[0-9]+(\.[0-9])? km)( · .+)?""")
        val huge = "99999999999999999999"
        for (n in listOf("NaN", "Infinity", "-Infinity", "1e20", "-5", huge)) {
            for (text in listOf(
                "amenity=cafe within $n km", "amenity=cafe within ${n}km", "amenity=cafe near amenity=bench $n m",
                "amenity=cafe not near amenity=bar $n m", "amenity=cafe around me $n m", "amenity=cafe around Jordaan $n km",
                "amenity=cafe within $n km of Rijksmuseum",
            )) {
                val p = try { parse(text) } catch (e: Exception) { throw AssertionError("$text: $e", e) }
                val q = p.query
                val metres = find<Query.Within>(q).map { it.radius } + find<Query.Near>(q).map { it.maxDistance } + find<Query.NotNear>(q).map { it.minDistance }
                assertTrue("$text: $metres", metres.all { it.isFinite() && it >= 0.0 })
                val distances = p.chips.filter { it.kind == ChipKind.DISTANCE || it.symbol == "ui-locate" }
                assertTrue("$text: ${distances.map { it.label }}", distances.all { said.matches(it.label) && "2147483647" !in it.label })
            }
        }
        // the whole Earth: as far as two places on it are apart (pi times its mean radius, 6371.0088 km)
        for (far in listOf("$huge km", "30000 km", "${huge}m")) assertEquals(far, 20_015_114.4, find<Query.Within>(parse("amenity=cafe within $far").query).single().radius, 1.0)
        assertEquals(20_000_000.0, find<Query.Within>(parse("amenity=cafe within 20000 km").query).single().radius, 0.0)
        assertEquals(2000.0, find<Query.Within>(parse("amenity=cafe within 2 km").query).single().radius, 0.0)
        assertEquals(2500.0, find<Query.Within>(parse("amenity=cafe within 2,5km").query).single().radius, 0.0)
        assertEquals(500.0, find<Query.Within>(parse("amenity=cafe within .5 km").query).single().radius, 0.0)
        assertEquals(500.0, find<Query.Within>(parse("amenity=cafe around me 500 m").query).single().radius, 0.0)
        assertEquals(150.0, (parse("amenity=cafe near amenity=bench 150 m").query as Query.Near).maxDistance, 0.0)
    }

    @Test
    fun anIdTooLargeForOpenStreetMapIsNoId() {
        // OsmId.parse threw on it, which ended the Query screen as the digits were typed
        assertTrue(find<Query.Id>(parse("id:n99999999999999999999").query).isEmpty())
    }

    @Test
    fun roundTheClockIsNotMidnight() {
        for ((text, lang) in listOf("pharmacy 24h" to "en", "apotheek 24 uur" to "nl", "pharmacie 24h/24" to "fr", "pharmacie 24 heures" to "fr", "pharmacy 24/7" to "en")) {
            val p = parse(text, lang)
            // round the clock: "24/7", or every day from midnight to midnight
            assertTrue(text, filters(p.query).any { it.startsWith("opening_hours~") && "24/7" in it })
            assertTrue(text, find<Query.OpenAt>(p.query).isEmpty())
            assertTrue(text, p.unknown.isEmpty())
        }
        // a time is still a time
        assertEquals(OpenTime.Today(LocalTime.of(22, 0)), find<Query.OpenAt>(parse("bar open 22 uur", "nl").query).single().time)
        assertEquals(OpenTime.Today(LocalTime.of(0, 0)), find<Query.OpenAt>(parse("bar open at 24:00").query).single().time)
    }

    @Test
    fun tomorrowWithoutAClockIsReadOnThePhonesClock() {
        val tomorrow = java.time.ZonedDateTime.now().dayOfWeek.plus(1)
        val p = QueryParser.parse("bakery open tomorrow")
        val open = find<Query.OpenAt>(p.query).single().time
        // a run straddling midnight may see the next day
        assertTrue("$open", open == OpenTime.OnDay(tomorrow) || open == OpenTime.OnDay(tomorrow.plus(1)))
    }

    @Test
    fun somethingToDoThereIsAnIntent() {
        // a lake to swim: the lakes, wanting bathing allowed (likely with a bathing place on the shore)
        val lake = QueryParser.parse("lake to swim")
        assertEquals("swim", lake.intent)
        val want = (lake.query as Query.And).parts.filterIsInstance<Query.Want>().single()
        assertEquals(TagFilter.parse("swimming=yes or bathing=yes"), (want.part as Query.Tags).filter)
        assertEquals(ChipKind.AIM, lake.chips.last().kind)
        // the same in Dutch, German (one word) and French
        for ((text, lang) in listOf("meer om te zwemmen" to "nl", "Badesee" to "de", "lac pour se baigner" to "fr")) {
            val p = QueryParser.parse(text, lang)
            assertEquals(text, "swim", p.intent)
            assertEquals(text, lake.query, p.query)
        }
        // on its own, the places that serve it
        val alone = QueryParser.parse("where can I swim")
        assertEquals("swim", alone.intent)
        assertEquals(Intents.byId("swim")!!.filter, (alone.query as Query.Tags).filter)
        assertTrue(alone.structured)
        // a park to play: a playground in it, likely
        assertEquals("play", QueryParser.parse("park to play").intent)
    }

    @Test
    fun aWayFromOnePlaceToAnother() {
        fun route(text: String, lang: String = "en") = QueryParser.parse(text, lang).route
        assertEquals(RouteAsk("Westerkerk", "Anne Frank Huis", null, "from"), route("from Westerkerk to Anne Frank Huis"))
        // "van" may begin the start's name: kept apart for the start to be looked up with it too
        assertEquals(RouteAsk("gogh museum", "centraal station", null, "van"), route("van gogh museum naar centraal station", "nl"))
        assertEquals(RouteAsk(null, "Bahnhof", null, null), route("wie komme ich zum Bahnhof", "de"))
        assertEquals(RouteAsk("la gare", "la tour eiffel", null, "de"), route("de la gare a la tour eiffel", "fr"))
        // "de", "du" and "des" lead a way, in lower case as with capitals (the search field asks for no capital): a
        // capital may rescue a way, lower case never loses one (the search maintainer, 19 November)
        assertEquals(RouteAsk("Dam", "la gare", null, "de"), route("de Dam à la gare", "fr"))
        assertEquals(RouteAsk("dam", "la gare", null, "de"), route("de dam à la gare", "fr"))
        assertEquals(RouteAsk("Gare du Nord", "Bastille", null, "de"), route("de Gare du Nord à Bastille", "fr"))
        assertEquals(RouteAsk("gare du nord", "bastille", null, "de"), route("de gare du nord à bastille", "fr"))
        assertEquals(RouteAsk("Louvre", "la tour eiffel", null, "du"), route("du Louvre à la tour eiffel", "fr"))
        assertEquals(RouteAsk("louvre", "la tour eiffel", null, "du"), route("du louvre à la tour eiffel", "fr"))
        assertEquals(RouteAsk("l'hôtel", "la gare", null, "de"), route("de l'hôtel à la gare", "fr"))
        assertEquals(RouteAsk("invalides", "la tour eiffel", null, "des"), route("des invalides à la tour eiffel", "fr"))
        assertEquals(RouteAsk("Halles", "Bastille", null, "des"), route("des Halles à Bastille", "fr"))
        assertEquals(RouteAsk("bilt", "utrecht", null, "de"), route("de bilt naar utrecht", "nl"))
        assertEquals(RouteAsk("pijp", "centraal station", null, "de"), route("de pijp naar centraal station", "nl"))
        // and not where the end is no place (a time, "nearby", how it serves) or "des" is "some" before a kind: searches
        for (t in listOf("des cafés à Paris", "des cafés à paris", "Des cafés à Paris", "des toilettes à proximité",
            "du pain à proximité", "de la bière à emporter", "des restaurants ouverts jusqu'à 23h", "DES CAFÉS À PARIS")) assertEquals(t, null, route(t, "fr"))
        for (t in listOf("de supermarkt open tot 22 uur", "De supermarkt open tot 22 uur", "de Jumbo open tot 22 uur", "de jumbo open tot 22 uur"))
            assertEquals(t, null, route(t, "nl"))
        assertEquals(RouteAsk(null, "the nearest pharmacy", null, null), route("route to the nearest pharmacy"))
        assertEquals(RouteAsk(null, "Westerkerk", "BIKE", null), route("directions to Westerkerk by bike"))
        assertEquals(RouteAsk(null, "Albert Heijn", "WALK", null), route("walk to Albert Heijn"))
        assertEquals(RouteAsk("Amsterdam", "Utrecht", null, null), route("Amsterdam to Utrecht"))
        // not ways: a kind or something to do on either side, a time
        for (t in listOf("lake to swim", "park to walk the dog", "bike to rent", "open from 9 to 5", "cafe to work")) assertEquals(t, null, route(t))
    }

    /**
     * A town named like a word is a place (the search maintainer, 19 November, round 1c's point 1): an end is no place
     * only where its "to" word is part of what it says ("tot 22 uur", "à proximité", "à emporter"), with a place after
     * it or not, or where it is only a time. A lone word after a plain "to" ("naar best", "à orange") is a name.
     */
    @Test
    fun aTownNamedLikeAWordIsAPlace() {
        fun route(text: String, lang: String) = QueryParser.parse(text, lang).route
        // ways on eface0ba that were searches on 1b637154: Best, Orange and Billig are towns as well as words
        for ((t, l) in listOf("van eindhoven naar best" to "nl", "van eindhoven naar Best" to "nl", "van tilburg naar best" to "nl",
            "de bilt naar best" to "nl", "from eindhoven to best" to "en", "from eindhoven to best buy" to "en", "de lyon à orange" to "fr",
            "from avignon to orange" to "en", "from anaheim to orange" to "en", "von köln nach billig" to "de",
            // and ways that a looser rule must not lose
            "de cannes à nice" to "fr", "from the dam to there" to "en", "from Westerkerk to here" to "en",
            "van schiphol naar het centrum" to "nl", "from home to the nearest pharmacy" to "en", "van het werk naar huis" to "nl",
            "from heathrow to terminal 5" to "en",
        )) assertNotNull("$t ($l)", route(t, l))
        // searches: an end that is only a time, or one whose "to" word is part of what it says, a place after it or not
        for ((t, l) in listOf("from 9h to 18h" to "en", "de 9h à 18h" to "fr", "van 9 tot 17 uur" to "nl", "from 9am to 5pm" to "en",
            "von 9 Uhr bis 18 Uhr" to "de", "van maandag tot vrijdag" to "nl", "de supermarkt open tot 22 uur" to "nl",
            "de jumbo open tot 22 uur" to "nl", "des toilettes à proximité" to "fr", "du pain à proximité" to "fr",
            "du pain à emporter" to "fr", "de la bière à emporter" to "fr", "des restaurants ouverts jusqu'à 23h" to "fr",
            "de supermarkt open tot 22 uur in amsterdam" to "nl", "de jumbo open tot 22 uur bij het station" to "nl",
            "du pain à emporter à paris" to "fr",
            // and an end that is only how near, as on 1b637154
            "de la gare à 5 minutes" to "fr", "from the station to nearby" to "en",
        )) assertEquals("$t ($l)", null, route(t, l))
    }

    /**
     * A start with a name in it is a name (the search maintainer, 19 November, round 1c's point 2), typed in lower case
     * as well: a word no kind reads, with a hyphen or a "de" or "du" inside the start, or a brand of two words. "Des"
     * before a lone kind word is "some", the price accepted, and so is a kind with what it is like, or kinds joined.
     */
    @Test
    fun aStartWithANameInItIsAName() {
        fun route(text: String) = QueryParser.parse(text, "fr").route
        for (t in listOf("des champs-élysées à la concorde", "des jardins du luxembourg à la tour eiffel", "des galeries lafayette à l'opéra",
            "des arènes de nîmes à la gare", "des Jardins du Luxembourg à la tour Eiffel", "des Halles à Bastille",
        )) assertNotNull(t, route(t))
        for (t in listOf("des halles à bastille", "des halles à la gare", "des arènes à la gare", "des cafés à paris", "Des cafés à Paris",
            "DES CAFÉS À PARIS", "des cafés ouverts à paris", "des restaurants italiens à lyon", "des toilettes à proximité",
            "des restaurants ouverts jusqu'à 23h", "des bars à vin", "des cafés sympas à paris",
            // kinds joined by a hyphen, a "de" or side by side are kinds, as on 1b637154
            "des magasins de vêtements à lyon", "des vélos de location à lyon", "des bars-tabacs à paris", "des cafés restaurants à paris",
            "des chambres d'hôtes à paris",
            // a brand of one word is a kind's word as well
            "des lidl à lyon", "des starbucks à paris",
        )) assertEquals(t, null, route(t))
    }

    @Test
    fun waysAsOnTheirDayAndHoursNoWay() {
        fun route(text: String, lang: String) = QueryParser.parse(text, lang).route
        // ways on eface0ba that stay ways (the search maintainer's independent read, 19 November): "here" is the
        // searcher's place, not "nearby"; a possessive or "cet" is no article; towns whose names are words; "weg" and
        // "route" meet the from-to pattern first; "des" before a name
        for ((t, l) in listOf("from Westerkerk to here" to "en", "van de Dam naar hier" to "nl", "de la gare à ici" to "fr",
            "de mon hôtel à la gare" to "fr", "de notre camping à la plage" to "fr", "de cet hôtel à la gare" to "fr",
            "de markt naar het station" to "nl", "de tours à paris" to "fr", "de nice à cannes" to "fr", "de weg naar het station" to "nl",
            "de route naar utrecht" to "nl", "des Halles à Bastille" to "fr", "Des Cafés à Paris" to "fr",
            // and the search maintainer's run on eface0ba (19 November, "Shown")
            "De dam à la gare" to "fr", "De gare du nord à bastille" to "fr", "de l'aéroport à mon hôtel" to "fr", "De markt naar het station" to "nl",
            "de paris à lyon" to "fr", "de Paris à Lyon" to "fr", "de ma maison à l'école" to "fr", "de chez moi à la gare" to "fr",
            "de 5 rue de rivoli à bastille" to "fr", "du marché à la gare" to "fr", "de château-thierry à paris" to "fr", "de fontaine à grenoble" to "fr",
            "de bus naar het station" to "nl", "de trein naar utrecht" to "nl", "de kerk naar het park" to "nl",
            "de gare du nord à bastille" to "en", "de dam naar centraal station" to "en", "de dam naar centraal station" to "de",
        )) assertNotNull("$t ($l)", route(t, l))
        assertEquals(null, route("du pain à emporter", "fr"))
        // an end that is only a time is no way: hours, not a place ("from 9h to 18h" was a way on eface0ba)
        for ((t, l) in listOf("from 9h to 18h" to "en", "de 9h à 18h" to "fr")) assertEquals(t, null, route(t, l))
    }

    @Test
    fun aKindWithFiltersIsThatKindsView() {
        val now = java.time.ZonedDateTime.of(2026, 11, 3, 15, 0, 0, 0, java.time.ZoneId.of("Europe/Amsterdam"))
        fun view(text: String) = KindViews.of(QueryParser.parse(text, "en", now), now)
        val vegan = view("vegan restaurant open now")!!
        assertEquals("preset:amenity/restaurant", vegan.node.id)
        assertEquals(setOf("diet:vegan=~yes", "diet:vegan=~only", "@open=now"), vegan.selection.ids().toSet())
        // a time asked about, a circle, an order
        val late = view("restaurant open after 22:00 with vegan options within 10 min walk")!!
        assertEquals(java.time.LocalDateTime.of(2026, 11, 3, 22, 0), late.at)
        assertEquals(Travel.metres(10.0, TravelMode.WALK), late.radius!!, 0.0)
        assertEquals(Order.NEAREST, view("nearest pharmacy")!!.order)
        // a cuisine is the restaurants' cuisine; one key's values are their kind's narrowest node with them chosen
        assertEquals(setOf("cuisine=pizza"), view("pizza")!!.selection.ids().toSet())
        val bars = view("bar open tonight")!!
        assertEquals("cat:drinks", bars.node.id)
        assertTrue("amenity=pub" in bars.selection.ids() && "@open=tonight" in bars.selection.ids())
        // without: those that say no and those that say nothing
        assertEquals(setOf("wheelchair=~no", "wheelchair=!"), view("toilets not wheelchair accessible")!!.selection.ids().toSet())
        // more than a view holds stays a query
        for (t in listOf("restaurant near a park", "charger 150 kW", "how many benches", "cinema after dinner")) assertEquals(t, null, view(t))
    }

    /** The reviewer's W4 (18 November): a "not" that nothing takes does not land on the next thing. */
    @Test
    fun aNotThatNothingTakesLandsOnNothingElse() {
        val dear = parse("restaurant niet te duur in Utrecht", "nl")
        assertTrue("$dear", find<Query.Not>(dear.query).none { it.part is Query.InArea })
        assertEquals(listOf("Utrecht"), find<Query.InArea>(dear.query).map { it.name })
        val monday = parse("restaurant not open on monday")
        val openMonday = { q: Query -> q is Query.OpenAt && (q.time as? OpenTime.OnDay)?.day == DayOfWeek.MONDAY }
        assertTrue("${monday.query}", find<Query.ClosedOn>(monday.query).any { it.day == DayOfWeek.MONDAY } ||
            find<Query.Not>(monday.query).any { n -> find<Query.OpenAt>(n.part).any(openMonday) })
    }

    /**
     * A question for the time asks no "open now" (Search's M4): "hoe laat", "wann" and "when does" ask the library's hours,
     * and find it closed as well as open.
     */
    @Test
    fun aQuestionForTheTimeAsksNoOpenNow() {
        for ((line, lang) in listOf("hoe laat de bibliotheek opent" to "nl", "wann die Bibliothek öffnet" to "de", "when does the library open" to "en")) {
            val p = parse(line, lang)
            assertEquals("$line: asks the hours", Ask.HOURS, p.ask)
            assertEquals("$line: the library", listOf("amenity=library"), filters(p.query))
            assertTrue("$line: not open now: ${p.query}", find<Query.OpenAt>(p.query).isEmpty())
        }
    }

    /**
     * An "open now" said with a word of the moment or of duty stays where the hours are asked (Search's F2): "open now",
     * "nog open", "jetzt geöffnet", "ouverte maintenant", "dienstdoende", "de garde" ask both, open now and its hours;
     * the bare verb asks the hours alone, as M4 has it.
     */
    @Test
    fun anOpenNowSaidWithAWordOfTheMomentStaysWhereTheHoursAreAsked() {
        for ((line, lang) in listOf(
            "which shops are open now and when do they close" to "en", "pharmacy open now closing time" to "en",
            "apotheek nu open sluitingstijd" to "nl", "opening hours of pharmacies open now" to "en",
            "Apotheke jetzt geöffnet bis wann" to "de", "pharmacie ouverte maintenant jusqu'à quelle heure" to "fr",
            "pharmacy still open closing time" to "en", "pharmacy currently open closing time" to "en",
            "apotheek nog open sluitingstijd" to "nl", "Apotheke noch geöffnet bis wann" to "de",
            "pharmacie encore ouverte jusqu'à quelle heure" to "fr",
            "dienstdoende apotheek openingstijden" to "nl", "Notdienst Apotheke Öffnungszeiten" to "de", "pharmacie de garde horaires" to "fr",
        )) {
            val p = parse(line, lang)
            assertEquals("$line: asks the hours", Ask.HOURS, p.ask)
            assertTrue("$line: open now: ${p.query}", find<Query.OpenAt>(p.query).any { it.time == OpenTime.Now })
        }
        for ((line, lang) in listOf(
            "what time does the pharmacy open" to "en", "when is the pharmacy open" to "en", "when does the library open" to "en",
            "hoe laat de bibliotheek opent" to "nl", "wann die Bibliothek öffnet" to "de", "wanneer gaat de supermarkt open" to "nl",
        )) {
            val p = parse(line, lang)
            assertEquals("$line: asks the hours", Ask.HOURS, p.ask)
            assertTrue("$line: not open now: ${p.query}", find<Query.OpenAt>(p.query).isEmpty())
        }
    }

    /**
     * The lexicon's two gaps at "open now" (Search's G9): French "actuellement ouverte", "ouverts" and "ouvertes" stand
     * beside "actuellement ouvert" ("actuellement" was an area); German "Notdienstapotheke", the pharmacies on duty,
     * names the pharmacy too, as the night pharmacies' names do (it read open now and no kind). Dutch "dienstdoende
     * apotheek" and French "pharmacie de garde" read so already.
     */
    @Test
    fun theWordsOfOpenNowAndOfDutyAreAllRead() {
        for ((line, lang) in listOf(
            "pharmacie actuellement ouverte horaires" to "fr", "pharmacies actuellement ouvertes horaires" to "fr",
            "magasins actuellement ouverts horaires" to "fr", "Notdienstapotheke Öffnungszeiten" to "de",
            "Notdienstapotheken Öffnungszeiten" to "de", "dienstdoende apotheek openingstijden" to "nl", "pharmacie de garde horaires" to "fr",
        )) {
            val p = parse(line, lang)
            assertEquals("$line: asks the hours", Ask.HOURS, p.ask)
            assertTrue("$line: open now: ${p.query}", find<Query.OpenAt>(p.query).any { it.time == OpenTime.Now })
            assertTrue("$line: no area: ${p.query}", find<Query.InArea>(p.query).isEmpty())
        }
        for ((line, lang) in listOf(
            "pharmacie actuellement ouverte horaires" to "fr", "Notdienstapotheke Öffnungszeiten" to "de", "Notdienstapotheke" to "de",
            "Notdienstapotheken" to "de", "dienstdoende apotheek" to "nl", "pharmacie de garde" to "fr",
        )) {
            val p = parse(line, lang)
            assertTrue("$line: the pharmacy: ${p.query}", "value=pharmacy" in "${p.query}")
            assertTrue("$line: open now: ${p.query}", find<Query.OpenAt>(p.query).any { it.time == OpenTime.Now })
        }
    }

    /** The reviewer's W5: two times are no way's ends. */
    @Test
    fun twoTimesAreNoWaysEnds() {
        val between = parse("bakkerij open tussen 7:00 en 8:00", "nl")
        assertEquals(null, between.route)
        assertTrue("${between.query}", find<Query.OpenAt>(between.query).isNotEmpty())
        assertEquals(null, parse("bakery open between 7:00 and 8:00").route)
        assertEquals(null, parse("cafe open between 10 pm and 11 pm").route)
    }

    /**
     * The reviewer's W6: minutes are the metres the results' own minutes give back (Travel), for each way of going; and
     * Search's S1: the figures as numbers, and every n of a day exact (n's metres say at most n, one metre more says more).
     */
    @Test
    fun minutesAreTheMetresTheResultsOwnMinutesGiveBack() {
        for ((text, metres) in listOf(
            "cafe within 5 min walk" to 307, "cafe within 10 min walk" to 615, "restaurants within 15 minutes walk" to 923,
            "cafe 1 min walk" to 61, "cafe within 120 min walk" to 7_384, "cafe within 10min walk" to 615,
            "bar 2 min by bike" to 200, "bar 5 min by bike" to 800, "pharmacy 10 minutes by bike" to 1_800, "bar 15min by bike" to 2_800,
            "cafe 5 min by car" to 297, "cafe 10 min by car" to 1_785, "beach within 30 minutes drive" to 13_571, "cafe 3 min drive" to 0,
        )) assertEquals(text, metres.toDouble(), find<Query.Within>(parse(text).query).single().radius, 0.0)
        for (mode in TravelMode.entries) for (n in 1..1_440) {
            val m = Travel.metres(n.toDouble(), mode)
            assertTrue("$n min ${mode.name.lowercase()}: ${m.toInt()} m is ${Travel.minutes(m, mode)} min", m == 0.0 || Travel.minutes(m, mode) <= n)
            if (m > 0) assertTrue("$n min ${mode.name.lowercase()}: ${m.toInt() + 1} m is still $n min", Travel.minutes(m + 1, mode) > n)
        }
    }

    /** [f]'s value, read on a thread of its own within a second, so that a figure read for ever cannot hold the build. */
    private fun <T> soon(what: String, f: () -> T): T {
        var out: Result<T>? = null
        val t = Thread { out = runCatching(f) }.apply { isDaemon = true; start() }
        t.join(1_000)
        assertFalse("$what: still read after a second", t.isAlive)
        return out!!.getOrThrow()
    }

    /** Search's S1: a minutes figure of any size is read at once; over a day is a day's, and none is no circle. */
    @Test
    fun aMinutesFigureOfAnySizeIsReadAtOnce() {
        for (text in listOf("cafe 9999999999 min", "cafes within 9999999999 min walk", "cafes within 2147483647 min drive")) {
            soon(text) { parse(text) }
        }
        for (mode in TravelMode.entries) {
            val day = soon("1440 ${mode.name}") { Travel.metres(1_440.0, mode) }
            assertTrue(mode.name, day > 0)
            for (more in listOf(1_441.0, 100_000.0, 9_999_999_999.0, Double.POSITIVE_INFINITY)) {
                assertEquals("$more ${mode.name}", day, soon("$more ${mode.name}") { Travel.metres(more, mode) }, 0.0)
            }
            for (none in listOf(0.0, -5.0, Double.NaN, Double.NEGATIVE_INFINITY)) {
                assertEquals("$none ${mode.name}", 0.0, soon("$none ${mode.name}") { Travel.metres(none, mode) }, 0.0)
            }
        }
        val drive = soon("cafes within 100000 min drive") { find<Query.Within>(parse("cafes within 100000 min drive").query).single().radius }
        assertEquals(Travel.metres(1_440.0, TravelMode.CAR), drive, 0.0)
    }

    /** Search's S3: a degree word ("too", "te", "zu") neither takes a "not" nor ends it; "not closed" is not closed. */
    @Test
    fun aDegreeWordPassesANotOn() {
        fun q(t: String, l: String) = parse(t, l).query.toString()
        for ((t, twin, l) in listOf(
            Triple("hotel not too close to the motorway", "hotel not close to the motorway", "en"),
            Triple("hotel niet te dicht bij de snelweg", "hotel niet dicht bij de snelweg", "nl"),
            Triple("hotel nicht zu nah an der autobahn", "hotel nicht nah an der autobahn", "de"),
            Triple("camping not too far from the beach", "camping not far from the beach", "en"),
        )) assertEquals(t, q(twin, l), q(t, l))
        // the twins read not near; the German one does not ("nah" is a word the parser does not know, older than W4):
        // reported to Search and left
        for ((twin, l) in listOf("hotel not close to the motorway" to "en", "hotel niet dicht bij de snelweg" to "nl"))
            assertTrue("$twin: ${q(twin, l)}", find<Query.NotNear>(parse(twin, l).query).isNotEmpty())
        // W4's own lines stay: nothing negated where the "not" lands on an unknown word
        for ((t, l) in listOf("restaurant niet te duur in Utrecht" to "nl", "restaurants not too expensive in utrecht" to "en", "restaurants not expensive in utrecht" to "en")) {
            val p = parse(t, l).query
            assertEquals("$t: $p", listOf("utrecht"), find<Query.InArea>(p).map { it.name!!.lowercase() })
            assertTrue("$t: $p", find<Query.Not>(p).isEmpty())
        }
        assertTrue(q("not chepa restaurants", "en"), find<Query.Not>(parse("not chepa restaurants").query).isEmpty())
        assertTrue(q("cafes not xyzzy open now", "en"), find<Query.Not>(parse("cafes not xyzzy open now").query).isEmpty())
        assertTrue(q("hotels not in amsterdam", "en"), find<Query.Not>(parse("hotels not in amsterdam").query).any { it.part is Query.InArea })
        // "not" and "closed" do not add up to closed
        assertEquals(q("shops open on sunday", "en"), q("shops not closed on sunday", "en"))
        assertTrue(q("shops not closed on sunday", "en"), find<Query.ClosedOn>(parse("shops not closed on sunday").query).isEmpty())
    }

    /**
     * Dutch "dicht" before "aan" or "op" and a place is nearness, never closed (Search's M5): no "open now", and with its
     * "niet" not near, as "niet te dicht bij" reads. Before "op" and a day it stays closed.
     */
    @Test
    fun dichtBeforeAanOrOpIsNearness() {
        for ((line, twin, other) in listOf(
            Triple("camping niet te dicht aan de snelweg", "camping niet te dicht bij de snelweg", "highway"),
            Triple("hotel niet dicht op het station", "hotel niet dicht bij het station", "railway"),
        )) {
            val q = parse(line, "nl").query
            assertTrue("$line: not open now, not closed: $q", find<Query.OpenAt>(q).isEmpty() && find<Query.ClosedOn>(q).isEmpty())
            assertTrue("$line: not near the $other: $q", find<Query.NotNear>(q).single().let { n -> filters(n.other).any { it.startsWith(other) } })
            assertTrue("$line: neither near nor in: $q", find<Query.Near>(q).isEmpty() && find<Query.Inside>(q).isEmpty())
            assertEquals(line, parse(twin, "nl").query, q)
        }
        assertEquals(listOf(DayOfWeek.SUNDAY), find<Query.ClosedOn>(parse("winkels dicht op zondag", "nl").query).map { it.day })
    }

    /**
     * A sort word takes its "not", and nothing after it is negated by it (Search's M6): open now, cheapest first; and so
     * in Utrecht, and with a terrace.
     */
    @Test
    fun aSortWordTakesItsNot() {
        for (line in listOf("restaurants not too cheap open now", "restaurants not too cheap in utrecht", "restaurants not too cheap with a terrace")) {
            val q = parse(line).query
            assertEquals("$line: cheapest first", listOf(SortBy.CHEAPEST), find<Query.Sort>(q).map { it.by })
            assertTrue("$line: nothing negated: $q", find<Query.Not>(q).isEmpty() && "=no" !in filters(q).joinToString())
        }
        assertTrue("open now", find<Query.OpenAt>(parse("restaurants not too cheap open now").query).single().time == OpenTime.Now)
        assertEquals("in utrecht", listOf("utrecht"), find<Query.InArea>(parse("restaurants not too cheap in utrecht").query).map { it.name })
        assertTrue("with a terrace", "outdoor_seating=yes" in filters(parse("restaurants not too cheap with a terrace").query))
    }

    /** Each way of [aTownNamedLikeAWordIsAPlace] goes from its start to its end (Search's S8: a way, not any way). */
    @Test
    fun aTownNamedLikeAWordIsAPlaceFromItsStartToItsEnd() {
        val wrong = ArrayList<String>()
        for ((t, l, ends) in listOf(
            Triple("van eindhoven naar best", "nl", "eindhoven" to "best"), Triple("van eindhoven naar Best", "nl", "eindhoven" to "Best"),
            Triple("van tilburg naar best", "nl", "tilburg" to "best"), Triple("de bilt naar best", "nl", "bilt" to "best"),
            Triple("from eindhoven to best", "en", "eindhoven" to "best"), Triple("from eindhoven to best buy", "en", "eindhoven" to "best buy"),
            Triple("de lyon à orange", "fr", "lyon" to "orange"), Triple("from avignon to orange", "en", "avignon" to "orange"),
            Triple("from anaheim to orange", "en", "anaheim" to "orange"), Triple("von köln nach billig", "de", "köln" to "billig"),
            Triple("de cannes à nice", "fr", "cannes" to "nice"), Triple("from the dam to there", "en", "the dam" to "there"),
            Triple("from Westerkerk to here", "en", "Westerkerk" to "here"), Triple("van schiphol naar het centrum", "nl", "schiphol" to "het centrum"),
            Triple("from home to the nearest pharmacy", "en", "home" to "the nearest pharmacy"), Triple("van het werk naar huis", "nl", "het werk" to "huis"),
            Triple("from heathrow to terminal 5", "en", "heathrow" to "terminal 5"),
        )) {
            val r = QueryParser.parse(t, l).route
            if (r == null || r.from to r.to != ends) wrong += "$t ($l): ${r?.from} to ${r?.to}"
        }
        assertTrue(wrong.joinToString("\n"), wrong.isEmpty())
    }

    /**
     * A phrase of the lexicon that begins at the "to" word is what the line says, whatever its chip (Search's W8): "de la
     * bière au soleil" is a search, as "du café à l'ombre" is; "de paris au mans" stays a way, and so does "from home to
     * work", whose "to work" is an aim's phrase.
     */
    @Test
    fun aPhraseThatBeginsAtTheToWordIsWhatTheLineSays() {
        fun route(text: String, lang: String) = QueryParser.parse(text, lang).route
        for (t in listOf("de la bière au soleil", "du café à l'ombre")) assertEquals(t, null, route(t, "fr"))
        assertEquals("paris" to "mans", route("de paris au mans", "fr")?.let { it.from to it.to })
        assertEquals("home" to "work", route("from home to work", "en")?.let { it.from to it.to })
    }

    /**
     * "Ins", "in die", "zum" and "zur" after "von" or "vom" lead to the end, and the French "d'" starts a way (Search's
     * W9); "ins kino" alone stays a search, and "d'autres cafés à paris" is "some".
     */
    @Test
    fun theGermanAndFrenchWaysThatWereMissing() {
        fun route(text: String, lang: String) = QueryParser.parse(text, lang).route?.let { it.from to it.to }
        assertEquals("flughafen" to "zentrum", route("vom flughafen ins zentrum", "de"))
        assertEquals("bahnhof" to "altstadt", route("vom bahnhof in die altstadt", "de"))
        assertEquals("flughafen" to "zentrum", route("vom flughafen zum zentrum", "de"))
        assertEquals("köln" to "innenstadt", route("von köln zur innenstadt", "de"))
        assertEquals(null, route("ins kino", "de"))
        assertEquals("avignon" to "orange", route("d'avignon à orange", "fr"))
        assertEquals(route("de lyon à orange", "fr")?.second, route("d'avignon à orange", "fr")?.second)
        assertEquals(null, route("d'autres cafés à paris", "fr"))
    }

    /**
     * The sun in the afternoon, in the morning or with a terrace is the sun, as "terrace with afternoon sun" is, not
     * Sunday; "terras met zon" too (Search's W10). A "sun" by an opening stays Sunday. And the lines of S1's deleted
     * `theSunIsNotSunday` that W10 did not take, with a terrace's sun and its amount (Search's X1).
     */
    @Test
    fun theSunIsTheSunAndSundayStaysSunday() {
        fun sunday(text: String, lang: String = "en") = "SUNDAY" in parse(text, lang).query.toString()
        fun sun(text: String, lang: String = "en") = parse(text, lang).chips.any { it.symbol == "ui-sun" && it.kind != ChipKind.OPEN }
        assertTrue(sun("terrace with afternoon sun"))
        assertFalse(sunday("terrace with afternoon sun"))
        for ((t, l) in listOf(
            "terrace in the afternoon sun" to "en", "cafe in the morning sun" to "en", "terrace with sun" to "en", "terras met zon" to "nl",
            "cafe in the sun" to "en", "bench in the evening sun" to "en", "terrace sun" to "en", "terrace with lots of sun" to "en",
        )) {
            assertTrue("$t: the sun", sun(t, l))
            assertFalse("$t: not Sunday", sunday(t, l))
        }
        // a terrace's sun keeps the terrace, and so the places that have one: as "terrace with sun" reads
        assertEquals(parse("terrace with sun").query, parse("terrace sun").query)
        for (t in listOf("bkery opn sun", "open sun afternoon", "cafes open sun morning")) assertTrue("$t: Sunday", sunday(t))
    }

    /** "Cafes 10 min away" is "cafes within 10 min", not near a brand called Away (Search's W11). */
    @Test
    fun aDistanceAwayIsWithinIt() {
        assertEquals(parse("cafes within 10 min").query, parse("cafes 10 min away").query)
        assertEquals(parse("bakeries within 500 m").query, parse("bakeries 500 m away").query)
    }
}
