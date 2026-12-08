-- Orders schema and the queries the API runs.
CREATE TABLE customers (
    id BIGINT PRIMARY KEY,
    email VARCHAR(255) NOT NULL,
    created_at TIMESTAMP NOT NULL
);

CREATE TABLE orders (
    id BIGINT PRIMARY KEY,
    customer_id BIGINT NOT NULL REFERENCES customers (id),
    total NUMERIC(10, 2) NOT NULL,
    status VARCHAR(20) NOT NULL
);

CREATE INDEX idx_orders_customer ON orders (customer_id);

CREATE VIEW open_orders AS
SELECT o.id, o.total, c.email
FROM orders o
JOIN customers c ON c.id = o.customer_id
WHERE o.status = 'open';

CREATE FUNCTION order_total(order_id BIGINT) RETURNS NUMERIC AS $$
    SELECT total FROM orders WHERE id = order_id;
$$ LANGUAGE sql;

INSERT INTO customers (id, email, created_at)
VALUES (1, 'a@example.com', now());

UPDATE orders SET status = 'paid' WHERE id = 42;

DELETE FROM orders WHERE status = 'cancelled';
