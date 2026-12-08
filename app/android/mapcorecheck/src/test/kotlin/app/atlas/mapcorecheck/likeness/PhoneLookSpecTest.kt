package app.atlas.mapcorecheck.likeness

import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

/**
 * The phone look tool follows the app's defaults (Engine's phonelook-defaults, 8 December): the screen's haze, vignette
 * and grain are off where the Look settings are unset (the app's screenEffectsOn since 2 December), and
 * `-Datlas.phonelook.screen` switches any of them on ([PhoneLook.Spec.screen]); a view's notes say which it drew with.
 */
class PhoneLookSpecTest {
    @Test
    fun theScreensEffectsAreOffWhereNoneIsNamedAsTheAppsAreUnset() {
        assertEquals(Triple(false, false, false), PhoneLook.Spec.screen(null))
        assertEquals(Triple(false, false, false), PhoneLook.Spec.screen(""))
        assertEquals(Triple(false, false, false), PhoneLook.Spec.screen("none"))
        assertEquals("none", PhoneLook.Spec.screenWords(PhoneLook.Spec.screen(null)))
    }

    @Test
    fun thePropertyNamesTheEffectsSwitchedOn() {
        assertEquals(Triple(true, false, true), PhoneLook.Spec.screen("haze, grain"))
        assertEquals(Triple(true, true, true), PhoneLook.Spec.screen("haze,vignette,grain"))
        assertEquals("haze, grain", PhoneLook.Spec.screenWords(Triple(true, false, true)))
        assertEquals("haze, vignette, grain", PhoneLook.Spec.screenWords(Triple(true, true, true)))
        assertThrows(IllegalArgumentException::class.java) { PhoneLook.Spec.screen("bloom") }
    }
}
