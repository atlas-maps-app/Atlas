package app.atlas.mapview.vk

import app.atlas.mapview.MapStatus

/** What the core said of its last frame's picture ([CoreMap], from each frame it presented). */
internal interface CorePicture {
    /** Final: every tile the view wants drawn by itself and every fade done (the frame's blend too). */
    val complete: Boolean

    /** Every tile the view wants drawn by itself, whatever still fades: the picture as it will stay. */
    val whole: Boolean
}

/** What the map says of its picture: the rules the map (`MapController`) applies, apart from it (EdgeTest reads them). */
internal object MapStatusRule {
    /**
     * Where the core draws the camera's place: ready once its picture is whole and shows (the start's paper fading from
     * it, [StartCover.showing]), however its tiles still fade in (loadfacts, 1 December 2026: nothing waits for a fade);
     * loading until then.
     */
    fun drawn(picture: CorePicture, cover: StartCover): MapStatus =
        if (picture.complete && cover.started) MapStatus.Ready else MapStatus.Loading(null) // the red trial: today's rule
}
