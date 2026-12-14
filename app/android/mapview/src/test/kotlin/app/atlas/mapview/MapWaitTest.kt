package app.atlas.mapview

import org.junit.Assert.assertEquals
import org.junit.Test
import java.lang.reflect.Modifier
import java.lang.reflect.ParameterizedType
import java.lang.reflect.Type
import java.lang.reflect.WildcardType

/**
 * What the map waits for is facts with no words in them (loadfacts, decision 4; the verdict of 14 December 2026, mend 5
 * added): the one string a wait carries is a server's name. Read over the type's fields, its lists' and its own types'
 * all the way down, so a field added later is seen.
 */
class MapWaitTest {
    /** Every string [c] holds, as `Type.field`, through its lists and own types (not enums, the JDK's, Kotlin's). */
    private fun strings(c: Class<*>, seen: MutableSet<Class<*>> = HashSet()): List<String> {
        if (!seen.add(c)) return emptyList()
        val out = ArrayList<String>()
        for (f in c.declaredFields) {
            if (Modifier.isStatic(f.modifiers)) continue
            for (t in typesOf(f.genericType)) {
                when {
                    CharSequence::class.java.isAssignableFrom(t) -> out += "${c.simpleName}.${f.name}"
                    t.isEnum || t.isPrimitive || t.name.startsWith("java.") || t.name.startsWith("kotlin.") -> Unit
                    else -> out += strings(t, seen)
                }
            }
        }
        return out
    }

    /** The classes a field's type names: itself and its type arguments (a list's elements), all the way down. */
    private fun typesOf(t: Type): List<Class<*>> = when (t) {
        is Class<*> -> listOf(t)
        is ParameterizedType -> typesOf(t.rawType) + t.actualTypeArguments.flatMap(::typesOf)
        is WildcardType -> t.upperBounds.flatMap(::typesOf)
        else -> emptyList()
    }

    @Test
    fun theWaitCarriesNoWordsButAServersName() {
        // the last server asked, and each other server's end in its round: their names alone, no message of theirs
        assertEquals(listOf("HostEnd.host", "MapWait.host"), strings(MapWait::class.java).sorted())
    }
}
