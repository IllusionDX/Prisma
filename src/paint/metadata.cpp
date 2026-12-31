#include "paint/metadata.h"

namespace prisma {

namespace {

// XML has five characters that mean something else inside text, and a title with an
// ampersand in it would otherwise make the whole packet unreadable to whatever opens
// the file.
std::string escaped(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out += c; break;
        }
    }
    return out;
}

// One element, or nothing at all when the field is empty: a file claiming a credit it
// does not have is worse than one that says less.
void element(std::string &out, const char *name, const std::string &value)
{
    if (value.empty()) return;
    out += "   <";
    out += name;
    out += '>';
    out += escaped(value);
    out += "</";
    out += name;
    out += ">\n";
}

} // namespace

bool metadataEmpty(const Metadata &metadata)
{
    return metadata.title.empty() && metadata.author.empty() && metadata.credit.empty()
           && metadata.copyright.empty() && metadata.license.empty()
           && metadata.software.empty() && metadata.date.empty();
}

std::string xmpPacket(const Metadata &metadata)
{
    std::string out;
    out += "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n";
    out += "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"";
    out += escaped(metadata.software);
    out += "\">\n <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n";
    out += "  <rdf:Description rdf:about=\"\"\n";
    out += "    xmlns:dc=\"http://purl.org/dc/elements/1.1/\"\n";
    out += "    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"\n";
    out += "    xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"\n";
    out += "    xmlns:xmpRights=\"http://ns.adobe.com/xap/1.0/rights/\">\n";
    if (!metadata.title.empty()) {
        out += "   <dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">";
        out += escaped(metadata.title);
        out += "</rdf:li></rdf:Alt></dc:title>\n";
    }
    if (!metadata.author.empty()) {
        out += "   <dc:creator><rdf:Seq><rdf:li>";
        out += escaped(metadata.author);
        out += "</rdf:li></rdf:Seq></dc:creator>\n";
    }
    if (!metadata.copyright.empty()) {
        out += "   <dc:rights><rdf:Alt><rdf:li xml:lang=\"x-default\">";
        out += escaped(metadata.copyright);
        out += "</rdf:li></rdf:Alt></dc:rights>\n";
    }
    element(out, "photoshop:Credit", metadata.credit);
    element(out, "xmp:CreatorTool", metadata.software);
    element(out, "xmp:MetadataDate", metadata.date);
    element(out, "xmpRights:WebStatement", metadata.license);
    // The rights flag says the file carries a rights statement at all, which is what
    // makes a program that reads it look for one.
    if (!metadata.copyright.empty() || !metadata.license.empty())
        out += "   <xmpRights:Marked>True</xmpRights:Marked>\n";
    out += "  </rdf:Description>\n </rdf:RDF>\n</x:xmpmeta>\n";
    out += "<?xpacket end=\"w\"?>";
    return out;
}

} // namespace prisma
