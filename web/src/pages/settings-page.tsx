import { Languages } from "lucide-react";
import { useState } from "react";
import { NativeSelect } from "@/components/ui/native-select";
import { chooseLanguage, type Preference, preference, useMessages } from "@/i18n";

export function SettingsPage() {
  const t = useMessages();
  const [choice, setChoice] = useState(preference);
  const labels: Record<Preference, string> = {
    system: t("settings.system"),
    "zh-Hans": t("settings.simplified"),
    "zh-Hant": t("settings.traditional"),
    en: t("settings.english"),
  };
  return (
    <section className="h-full overflow-auto">
      <div className="mx-auto max-w-3xl px-5 py-8 sm:px-10 sm:py-14">
        <h1 className="text-2xl font-semibold tracking-tight">{t("common.settings")}</h1>
        <div className="mt-7 flex flex-wrap items-center justify-between gap-4 border-y py-6">
          <div className="min-w-0 basis-72 grow">
            <label
              htmlFor="interface-language"
              className="flex items-center gap-2 text-sm font-medium"
            >
              <Languages className="size-4" />
              {t("settings.language")}
            </label>
            <p id="language-help" className="mt-2 text-xs leading-5 text-muted-foreground">
              {t("settings.help")}
            </p>
          </div>
          <NativeSelect
            id="interface-language"
            aria-describedby="language-help"
            className="h-10 w-full rounded-lg border bg-background px-3 text-sm focus-visible:outline-ring sm:w-48"
            value={choice}
            onChange={(event) => {
              const next = event.target.value as Preference;
              setChoice(next);
              chooseLanguage(next);
            }}
          >
            {Object.entries(labels).map(([value, label]) => (
              <option key={value} value={value} lang={value === "system" ? undefined : value}>
                {label}
              </option>
            ))}
          </NativeSelect>
        </div>
      </div>
    </section>
  );
}
