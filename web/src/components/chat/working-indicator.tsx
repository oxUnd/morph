export function WorkingIndicator() {
  return (
    <span className="inline-flex items-center gap-2">
      <span aria-hidden="true" className="working-dot size-1.5 shrink-0 rounded-full bg-primary" />
      <span className="working-label">Working</span>
    </span>
  );
}
