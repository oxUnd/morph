import i18next from "i18next";
import { initReactI18next, useTranslation } from "react-i18next";
import en from "./en/messages.json";
import values from "./en/values.json";
import simplified from "./zh-Hans/messages.json";
import simplifiedValues from "./zh-Hans/values.json";
import traditional from "./zh-Hant/messages.json";
import traditionalValues from "./zh-Hant/values.json";

const resources = {
  en: { translation: en, values },
  "zh-Hans": { translation: simplified, values: simplifiedValues },
  "zh-Hant": { translation: traditional, values: traditionalValues },
} satisfies Record<string, { translation: typeof en; values: typeof values }>;
type Locale = keyof typeof resources;
export type Preference = "system" | Locale;
const storageKey = "morph_locale";
export function preference(): Preference {
  try {
    const value = localStorage.getItem(storageKey);
    if (value && Object.hasOwn(resources, value)) return value as Locale;
  } catch {
    /* Storage can be disabled. */
  }
  return "system";
}
function resolveLocale(choice: Preference): Locale {
  if (choice !== "system") return choice;
  for (const tag of navigator.languages?.length ? navigator.languages : [navigator.language]) {
    try {
      const language = new Intl.Locale(tag);
      if (language.language === "zh")
        return language.maximize().script === "Hant" ? "zh-Hant" : "zh-Hans";
      if (language.language === "en") return "en";
    } catch {
      /* Ignore malformed language tags. */
    }
  }
  return "en";
}
const instance = i18next.createInstance();
instance.use(initReactI18next).init({
  resources,
  lng: import.meta.env.MODE === "test" ? "en" : resolveLocale(preference()),
  fallbackLng: "en",
  load: "currentOnly",
  keySeparator: false,
  initAsync: false,
  interpolation: { escapeValue: false },
});
export function locale() {
  return instance.language;
}
export function msg(key: keyof typeof en, options?: Record<string, unknown>): string {
  return instance.t(key, options ?? {});
}
export function valueLabel(value: string) {
  return Object.hasOwn(values, value) ? instance.t(value, { ns: "values" }) : value;
}
export function useMessages() {
  useTranslation();
  return msg;
}
function updateDocument() {
  document.documentElement.lang = locale();
  document.title = msg("settings.workspace");
}
export function initLanguage() {
  updateDocument();
  instance.on("languageChanged", updateDocument);
  window.addEventListener("languagechange", () => {
    if (preference() === "system") void instance.changeLanguage(resolveLocale("system"));
  });
}
export function chooseLanguage(choice: Preference) {
  try {
    if (choice === "system") localStorage.removeItem(storageKey);
    else localStorage.setItem(storageKey, choice);
  } catch {
    /* Keep the selection for this page even without storage. */
  }
  void instance.changeLanguage(resolveLocale(choice));
}

type PluralKey<K> = K extends `${infer Base}_other` ? Base : never;
export function quantity(
  key: PluralKey<keyof typeof en>,
  count: number,
  options: Record<string, unknown> = {},
): string {
  return instance.t(key, { ...options, count });
}
export function displayName(value: string) {
  const label = valueLabel(value);
  return label.charAt(0).toUpperCase() + label.slice(1);
}

export function apiMessage(value: string) {
  if (value === "invalid username or password") return msg("errors.invalidCredentials");
  if (value === en["errors.invalid_invitation"]) return msg("errors.invalid_invitation");
  const key = `errors.${value}`;
  return Object.hasOwn(en, key) ? msg(key as keyof typeof en) : value;
}

// The Node relay shares validation with the browser. Localize its diagnostics
// at the presentation boundary and keep protocol messages language-independent.
const diagnostics = new Map<string, keyof typeof en>(
  (
    [
      "canvas.aBoardSupports300PlacedObjectsAnd3000",
      "canvas.ambiguousCanvasIDs",
      "canvas.canvasConnectionIDsMustBeUnique",
      "canvas.canvasIDsMustBeUnique",
      "canvas.canvasItemIDsMustBeUnique",
      "canvas.canvasLayoutsAreLimitedTo8MiBShorten",
      "canvas.canvasOperationsRequireUniqueIDs",
      "canvas.canvasTextCheckpointChanged",
      "canvas.canvasTextEditIsTooLarge",
      "canvas.connectDistinctExistingInputsToAGenerationNode",
      "canvas.duplicateOrInvalidCanvasOperationTarget",
      "canvas.expectedPlainCanvasText",
      "canvas.groupsMustReferToFramesWithoutCircularNesting",
      "canvas.incompleteOrOversizedCanvasTextUpdate",
      "canvas.invalidCanvasFieldRemoval",
      "canvas.invalidCanvasOrdering",
      "canvas.invalidCanvasTextCheckpoint",
      "canvas.invalidCanvasTextEdit",
      "canvas.numberedEditsNeedOnePinnedSourceAndOne",
      "canvas.numberedRegionsDoNotUseAPixelMask",
      "canvas.numberedRegionsEditImagesOnly",
      "canvas.unknownCanvasField",
      "canvas.unknownCanvasOrderingTarget",
      "canvas.versionsNeedUniqueIDsOneFileOrText",
      "canvas.workflowConnectionsCannotFormACycle",
    ] as const
  ).map((key) => [en[key], key]),
);
export function diagnostic(text: string) {
  const key = diagnostics.get(text);
  return key ? msg(key) : text;
}
