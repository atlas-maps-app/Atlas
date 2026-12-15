/*
 * Atlas addition to the vendored BRouter core, under Atlas's licence (the repository's `LICENSE`); BRouter's own files here stay MIT.
 * The reader's one way to routing data that is not a whole 5-degree file: a region's cells, published beside its map
 * (app/android/route/CELLS.md). The hooks that ask it sit in NodesCache, OsmFile, RoutingContext and RoutingEngine,
 * each between two comments that say ATLAS.
 */
package btools.mapaccess;

import java.io.IOException;

/**
 * Routing data by 1-degree square and 1/32-degree cell, for the squares no 5-degree file on the device holds.
 * It comes in with the route ({@code RoutingContext.cellSource}); {@link NodesCache} asks it only when neither segment
 * folder has the square's 5-degree file, so a whole file still answers first for every cell in it.
 */
public interface CellSource {

  /** What {@link Square#read} returns for a cell no region lists: unknown, read as a border, never as empty land. */
  int NOT_LISTED = -1;

  /**
   * The square at BRouter's {@code lonDegree} (0 to 359, the longitude plus 180) and {@code latDegree} (0 to 179, the
   * latitude plus 90), as {@link OsmFile} has them; or null when no region lists a cell of it, which reads as a missing
   * file does today.
   */
  Square square(int lonDegree, int latDegree) throws IOException;

  /** One 1-degree square: 1,024 cells, {@code subIdx = latStep * 32 + lonStep}. */
  interface Square {

    /** A name for BRouter's messages, as a file's name is. */
    String name();

    /** The source file's elevation type (an rd5's last trailer byte). */
    byte elevationType();

    /**
     * The cell's bytes, exactly as they are in BRouter's file, its own checksum at its end, into {@code buffer}; returns
     * their number, as {@link OsmFile#getDataInputForSubIdx} does: the bytes are in the buffer only when the size fits,
     * and a caller with a smaller buffer asks again with a bigger one. 0 is a listed cell known to hold no way;
     * {@link #NOT_LISTED} is a cell no region lists.
     *
     * @throws CellMissingException when a listed cell cannot be had: the search stops, it is never read as empty
     */
    int read(int subIdx, byte[] buffer) throws IOException;
  }

  /** A listed cell that cannot be had (not on the device, or its checksum is wrong): the route fails for it. */
  class CellMissingException extends IOException {
    public CellMissingException(String message) {
      super(message);
    }
  }
}
