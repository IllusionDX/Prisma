using Prisma.Application.Settings;

namespace Prisma.Application.Ports;

public interface IAppSettingsStore
{
    AppSettings Load();
    void Save(AppSettings settings);
}
