class_name Player
extends CharacterBody2D

signal died(score)

enum State { IDLE, RUNNING }

const SPEED := 220.0
const Bullet = preload("res://weapons/bullet.gd")

@export var health: int = 3
var state = State.IDLE
var _score := 0

@onready var sprite: Sprite2D = $Sprite2D


class Inventory:
	var items = []

	func add(item):
		items.append(item)


func _ready() -> void:
	var difficulty = OS.get_environment("GAME_DIFFICULTY")
	if difficulty == "hard":
		health = 1


func _physics_process(delta: float) -> void:
	velocity.x = Input.get_axis("left", "right") * SPEED
	move_and_slide()


func shoot() -> void:
	var bullet = Bullet.new()
	var trail = load("res://weapons/trail.gd")
	get_parent().add_child(bullet)


func take_damage(amount: int) -> void:
	health -= amount
	if health <= 0:
		died.emit(_score)


static func max_health() -> int:
	return 3
