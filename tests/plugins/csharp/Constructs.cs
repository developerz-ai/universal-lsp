// Everyday C#: every form a definition, a using or a use takes.
using System;
using System.Collections.Generic;
using static System.Math;
using Row = Example.Store.Record;
using Example.Store;
global using System.Linq;

[assembly: CLSCompliant(true)]

namespace Example.Shop
{
    public delegate double Mapper(double value);

    public enum Color : byte
    {
        Red,
        Green = 2,
    }

    [Flags]
    public enum Options { None = 0, Filled = 1 }

    public interface IShape
    {
        string Name { get; }
        double Area();
        string Describe() => $"shape {Area()}";
        static abstract int Sides { get; }
    }

    public record Point(double X, double Y);

    public record struct Size(double Width, double Height)
    {
        public double Area => Width * Height;
    }

    public readonly struct Meters
    {
        public double Value { get; init; }
        public static Meters operator +(Meters a, Meters b) => new() { Value = a.Value + b.Value };
        public static implicit operator double(Meters m) => m.Value;
    }

    public abstract partial class Base<T> : IDisposable where T : IShape, new()
    {
        public const int Limit = 8;
        private static int counter;
        protected readonly Repo repo;
        private readonly Dictionary<long, T> cache = new();
        public event EventHandler<EventArgs>? Changed;
        public event Action Saved { add { } remove { } }

        public string Label { get; private set; } = "";
        public int Size => cache.Count;
        public T this[long id] => cache[id];

        static Base() { counter = 0; }

        protected Base(Repo repo) => this.repo = repo;

        ~Base() { Dispose(); }

        protected abstract T Make(double size);

        public virtual R With<R>(Func<T, R> mapper) where R : class => mapper(Make(1));

        public void Dispose() { GC.SuppressFinalize(this); }

        partial void OnChanged();

        public class Cursor
        {
            public T? Current;
        }
    }

    public abstract partial class Base<T>
    {
        partial void OnChanged() { Changed?.Invoke(this, EventArgs.Empty); }
    }

    public sealed class Square : Base<Square>, IShape, IComparable<Square>
    {
        private readonly double side;
        public static int Sides => 4;
        public string Name { get; } = "square";

        public Square() : this(null!, 1) { }

        public Square(Repo repo, double side) : base(repo) { this.side = side; }

        public double Area() => side * side;

        protected override Square Make(double size) => new(repo, size);

        public int CompareTo(Square? other) => side.CompareTo(other?.side);

        public void Deconstruct(out double side, out string name) { side = this.side; name = Name; }
    }

    public static class ShapeExtensions
    {
        public static double Doubled(this IShape shape) => shape.Area() * 2;

        public static T? Largest<T>(this IEnumerable<T> shapes) where T : IShape =>
            shapes.MaxBy(s => s.Area());
    }

    public static class Program
    {
        [Obsolete("use TotalAsync")]
        public static double Total(IReadOnlyList<IShape> shapes, double scale = 1.0, params IShape[] extra)
        {
            double Scaled(IShape shape) => shape.Area() * scale;
            static double Twice(double v) => v * 2;

            Mapper twice = Twice;
            Func<double, double, double> add = (a, b) => a + b;
            var sum = 0.0;
            foreach (var shape in shapes)
            {
                sum = add(sum, twice(Scaled(shape)));
            }
            for (var i = 0; i < extra.Length; i++) sum += Abs(extra[i].Doubled());
            var kind = shapes.FirstOrDefault() switch
            {
                Square { Name: var name } => name,
                null => "none",
                var other => other.Describe(),
            };
            try
            {
                using var session = new Session();
                session.Save(sum);
            }
            catch (InvalidOperationException error) when (error.Message != kind)
            {
                throw new ApplicationException("total", error);
            }
            var (side, _) = new Square();
            var query = from s in shapes where s.Area() > side select s.Name;
            return shapes.Sum(s => s.Area()) + sum + query.Count();
        }

        public static async Task<Row?> LoadAsync(Repo repo, long id)
        {
            await foreach (var row in repo.All())
            {
                if (row is { Id: var found } && found == id) return row;
            }
            return null;
        }

        public static void Main(string[] args) => Console.WriteLine(Total(new[] { new Square() }));
    }
}

namespace Example.Shop.Models;

file class Hidden { }
