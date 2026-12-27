import { Select, type SelectProps } from "@/components/ui/select";

export function CanvasSelect(props: Omit<SelectProps, "density" | "canvasControl">) {
  return <Select {...props} density="compact" canvasControl />;
}
