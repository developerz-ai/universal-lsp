using System;
using System.Collections.Generic;
using Xunit;

namespace Shop.Orders
{
    public interface IPricer
    {
        decimal Price(Order order);
    }

    public enum Status { Open, Paid }

    public record Line(string Sku, int Quantity);

    public struct Money
    {
        public decimal Amount;
    }

    public class Order
    {
        private readonly List<Line> _lines = new List<Line>();

        public Status Status { get; private set; }

        public Order(string customer)
        {
            Customer = customer;
        }

        public string Customer { get; }

        public void Add(Line line)
        {
            _lines.Add(line);
        }

        public static string Region()
        {
            return Environment.GetEnvironmentVariable("SHOP_REGION") ?? "eu";
        }
    }

    public class FlatPricer : IPricer
    {
        public decimal Price(Order order)
        {
            return Order.Region() == "eu" ? 10m : 12m;
        }
    }

    public class OrderTests
    {
        [Fact]
        public void AddsALine()
        {
            var order = new Order("ada");
            order.Add(new Line("sku-1", 2));
        }
    }
}
