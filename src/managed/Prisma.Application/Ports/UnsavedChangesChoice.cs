namespace Prisma.Application.Ports;

// The three answers a document with unsaved changes can give before it is replaced or the
// window closes: save them first, throw them away, or stay. Cancel has to be possible when the
// prompt was opened by mistake.
public enum UnsavedChangesChoice
{
    Save,
    Discard,
    Cancel
}
