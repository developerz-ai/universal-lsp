export const GLOBALS = 1;

declare global {
  interface ShopWindow {
    shop: string;
  }
  var shopEnv: string;
  function boot(): void;
}

// Not in the global block: another module needs an import.
function hiddenBoot(): void {}
