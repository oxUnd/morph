export interface CurrentUser {
  user_id: string;
  username: string;
  role: "admin" | "user";
}
export interface ManagedUser extends CurrentUser {
  disabled: boolean;
  created_at: number;
  updated_at: number;
}
export interface Invitation {
  id: string;
  code_hint: string;
  label: string;
  created_by: string;
  status: "active" | "disabled" | "used" | "expired";
  enabled: boolean;
  uses: number;
  max_uses: number;
  expires_at: number | null;
  created_at: number;
  last_used_at: number | null;
}
export interface InvitationUse {
  user_id: string;
  username: string;
  used_at: number;
}
export interface Page<T> {
  items: T[];
  limit: number;
  offset: number;
  has_more: boolean;
}
export interface CreateInvitations {
  count: number;
  max_uses: number;
  expires_at: number | null;
  label: string;
}
