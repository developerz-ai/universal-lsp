import 'dart:io';

import 'package:test/test.dart';
import 'src/money.dart';

abstract class Pricer {
  int price(Order order);
}

enum Status { open, paid }

typedef Lines = List<Line>;

mixin Loggable {
  void log(String message) {
    stderr.writeln(message);
  }
}

class Line {
  final String sku;
  final int quantity;

  Line(this.sku, this.quantity);
}

class Order with Loggable {
  final String customer;
  final List<Line> _lines = [];
  Status status = Status.open;

  Order(this.customer);

  factory Order.open(String customer) => Order(customer);

  bool get isEmpty => _lines.isEmpty;

  void add(Line line) {
    _lines.add(line);
    log('added ${line.sku}');
  }
}

class FlatPricer implements Pricer {
  @override
  int price(Order order) => region() == 'eu' ? 10 : 12;
}

String region() => Platform.environment['SHOP_REGION'] ?? 'eu';

void main() {
  group('Order', () {
    test('adds a line', () {
      final order = Order.open('ada');
      order.add(Line('sku-1', 2));
      expect(FlatPricer().price(order), 10);
    });
  });
}
