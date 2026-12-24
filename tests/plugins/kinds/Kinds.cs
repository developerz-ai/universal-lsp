// What each construct of C# is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
namespace Example.Shop // defs: module Example.Shop
{
    public delegate double Mapper(double value); // defs: type Example.Shop.Mapper

    public enum Color : byte // defs: enum Example.Shop.Color
    {
        Red, // defs: enum_member Example.Shop.Color.Red
        Green = 2 // defs: enum_member Example.Shop.Color.Green
    }

    public interface IShape // defs: interface Example.Shop.IShape
    {
        string Name { get; } // defs: field Example.Shop.IShape.Name
        double Area(); // defs: method Example.Shop.IShape.Area
    }

    public record Point(double X); // defs: class Example.Shop.Point | field Example.Shop.Point.X
    public record struct Size(double Width); // defs: struct Example.Shop.Size | field Example.Shop.Size.Width

    public readonly struct Meters // defs: struct Example.Shop.Meters
    {
        public double Value { get; init; } // defs: field Example.Shop.Meters.Value
        public static Meters operator +(Meters a, Meters b) => a; // defs: method Example.Shop.Meters.+
    }

    public abstract class Base : IShape // defs: class Example.Shop.Base
    {
        public const int Limit = 8; // defs: constant Example.Shop.Base.Limit
        public static readonly Base Empty = null!; // defs: constant Example.Shop.Base.Empty
        private readonly static int Twice = 2; // defs: constant Example.Shop.Base.Twice
        private static int counter; // defs: field Example.Shop.Base.counter
        private readonly int side; // defs: field Example.Shop.Base.side
        public event System.Action? Changed; // defs: field Example.Shop.Base.Changed
        public string Name { get; set; } = ""; // defs: field Example.Shop.Base.Name
        public int this[int id] => side; // defs: method Example.Shop.Base.this
        protected Base(int side) { this.side = side; } // defs: method Example.Shop.Base.Base
        public abstract double Area(); // defs: method Example.Shop.Base.Area
        public class Cursor // defs: class Example.Shop.Base.Cursor
        {
            public int At; // defs: field Example.Shop.Base.Cursor.At
        }
        public int Count() // defs: method Example.Shop.Base.Count
        {
            const int step = 1;
            int Next(int at) => at + step; // defs: function Example.Shop.Base.Count.Next
            return Next(counter);
        }
    }
}
