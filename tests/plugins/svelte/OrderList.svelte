<script lang="ts">
  import OrderRow from "./OrderRow.svelte";
  import { formatTotal } from "./money";

  interface Order {
    id: number;
    cents: number;
  }

  export let orders: Order[] = [];
  let filter = "";

  $: total = orders.reduce((sum, o) => sum + o.cents, 0);

  function clearFilter(): void {
    filter = "";
  }
</script>

<section id="orders" class="order-list">
  <input bind:value={filter} placeholder="Filter" />
  <button on:click={clearFilter}>Clear</button>
  {#if orders.length > 0}
    {#each orders as order (order.id)}
      <OrderRow {order} />
    {/each}
  {:else}
    <p>No orders</p>
  {/if}
  <p class="total">{formatTotal(total)}</p>
</section>

<style>
  .order-list {
    padding: 8px;
  }

  .total {
    font-weight: bold;
  }
</style>
