<script setup lang="ts">
import { computed, ref } from "vue";
import OrderRow from "./OrderRow.vue";
import { formatTotal } from "./money";

interface Order {
  id: number;
  cents: number;
}

const props = defineProps<{ orders: Order[] }>();
const filter = ref("");

const total = computed(() => props.orders.reduce((sum, o) => sum + o.cents, 0));

function clearFilter(): void {
  filter.value = "";
}
</script>

<template>
  <section id="orders" class="order-list">
    <input v-model="filter" placeholder="Filter" />
    <button @click="clearFilter()">Clear</button>
    <OrderRow v-for="order in orders" :key="order.id" :order="order" />
    <p class="total">{{ formatTotal(total) }}</p>
  </section>
</template>

<style scoped lang="scss">
$gap: 8px;

.order-list {
  padding: $gap;

  .total {
    font-weight: bold;
  }
}
</style>
