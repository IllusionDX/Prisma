#ifndef PRISMA_PAINT_METADATA_H
#define PRISMA_PAINT_METADATA_H

#include <string>

namespace prisma {

// What a file says about who made it. Written, never read: this is authorship, and
// the program has nowhere that shows what a file carries, so a reader would have no
// one to read for. The title comes from the file's own name; the rest is the active
// author profile. Every field is optional: what is not known is left out rather than
// written empty.
struct Metadata {
    std::string title;
    std::string author;
    std::string credit;
    std::string copyright;
    std::string license;
    std::string software;   // what wrote the file, which is this program and its version
    std::string date;       // ISO 8601, the moment it was written
};

// True when there is nothing worth writing, which is what an export with metadata
// turned off leaves behind.
bool metadataEmpty(const Metadata &metadata);

// The XMP packet, which is what carries all of it: one XML string that PNG, JPEG and
// TIFF each put in their own place. It is the same packet wherever it goes, so a file
// that moves between programs keeps saying the same thing.
std::string xmpPacket(const Metadata &metadata);

} // namespace prisma

#endif // PRISMA_PAINT_METADATA_H
